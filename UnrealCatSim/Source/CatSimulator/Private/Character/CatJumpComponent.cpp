#include "CatJumpComponent.h"
#include "CatCharacter.h"
#include "CatAnimInstance.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "CollisionQueryParams.h"
#include "InputCoreTypes.h"

UCatJumpComponent::UCatJumpComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UCatJumpComponent::BeginPlay()
{
	Super::BeginPlay();
	if (ACatCharacter* C = Cat())
	{
		SavedAirControl = C->GetCharacterMovement()->AirControl;
		SavedBrakingFalling = C->GetCharacterMovement()->BrakingDecelerationFalling;
		SavedLateralFriction = C->GetCharacterMovement()->FallingLateralFriction;
		// tick after the movement so the predicted path starts where the cat is this frame (no trailing at a run)
		AddTickPrerequisiteComponent(C->GetCharacterMovement());
	}
}

ACatCharacter* UCatJumpComponent::Cat() const
{
	return Cast<ACatCharacter>(GetOwner());
}

FVector UCatJumpComponent::FeetLocation() const
{
	const ACatCharacter* C = Cat();
	return C ? C->GetActorLocation() - FVector(0, 0, C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) : FVector::ZeroVector;
}

FVector UCatJumpComponent::AimDirection() const
{
	const ACatCharacter* C = Cat();
	if (!C)
	{
		return FVector::ForwardVector;
	}
	// the WASD direction (camera-relative) when steering, otherwise where the camera looks
	const FVector In = C->GetCharacterMovement()->GetCurrentAcceleration().GetSafeNormal2D();
	if (!In.IsNearlyZero())
	{
		return In;
	}
	if (C->IsPlayerCat() && C->GetController())
	{
		return FRotator(0.f, C->GetController()->GetControlRotation().Yaw, 0.f).Vector();
	}
	return C->GetActorForwardVector().GetSafeNormal2D();
}

bool UCatJumpComponent::SolveBallistic(const FVector& S, const FVector& T, float G, float ClearHeight, FVector& OutV, float& OutTime, float& OutApexZ)
{
	if (G <= 0.f)
	{
		return false;
	}
	const float ApexZ = FMath::Max(S.Z, T.Z) + FMath::Max(1.f, ClearHeight);
	const float Vz = FMath::Sqrt(2.f * G * (ApexZ - S.Z));
	const float T1 = Vz / G;
	const float T2 = FMath::Sqrt(FMath::Max(0.f, 2.f * (ApexZ - T.Z) / G));
	const float Total = T1 + T2;
	if (Total <= KINDA_SMALL_NUMBER)
	{
		return false;
	}
	const FVector2D D(T.X - S.X, T.Y - S.Y);
	OutV = FVector(D.X / Total, D.Y / Total, Vz);
	OutTime = Total;
	OutApexZ = ApexZ;
	return true;
}

bool UCatJumpComponent::IsArcClear(const FVector& StartFeet, const FVector& V, float Time) const
{
	const ACatCharacter* C = Cat();
	UWorld* W = GetWorld();
	if (!C || !W)
	{
		return false;
	}
	const float HalfH = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatArc), false, C);
	const FCollisionShape Sphere = FCollisionShape::MakeSphere(8.f);
	const int32 Steps = 12;
	FVector Prev = StartFeet + FVector(0, 0, HalfH);
	for (int32 I = 1; I <= Steps; ++I)
	{
		const float T = Time * (float)I / (float)Steps;
		const FVector P = StartFeet + FVector(V.X * T, V.Y * T, V.Z * T - 0.5f * CatGravity_Static() * T * T) + FVector(0, 0, HalfH + 2.f);
		if (W->SweepTestByChannel(Prev, P, FQuat::Identity, ECC_Visibility, Sphere, Q))
		{
			return false;
		}
		Prev = P;
	}
	return true;
}

// ---- charged jump ---------------------------------------------------------------------------------------------

float UCatJumpComponent::GetCharge01() const
{
	if (!bCharging)
	{
		return 0.f;
	}
	return FMath::Clamp((ChargeHeld - TapTime) / FMath::Max(0.01f, FullChargeTime - TapTime), 0.f, 1.f);
}

float UCatJumpComponent::LaunchElevationDeg() const
{
	const ACatCharacter* C = Cat();
	if (!C || !C->IsPlayerCat() || !C->GetController())
	{
		return DefaultElevationDeg;
	}
	// + pitch = the camera looks up: a steeper, higher leap; a level camera gives a flat, long one
	const double Pitch = FRotator::NormalizeAxis(C->GetController()->GetControlRotation().Pitch);
	// crouched: the same camera control over a lower band - a flat, long pounce
	return (float)FMath::GetMappedRangeValueClamped(CameraPitchRange, C->bIsCrouched ? PounceElevationRange : LaunchElevationRange, Pitch);
}

FVector UCatJumpComponent::ChargedLaunchVelocity(float Charge01) const
{
	const ACatCharacter* C = Cat();
	if (!C)
	{
		return FVector::ZeroVector;
	}
	const UCharacterMovementComponent* Move = C->GetCharacterMovement();
	const float ElevDeg = LaunchElevationDeg();
	float Speed = 0.f;
	if (C->bIsCrouched)
	{
		Speed = FMath::Lerp(MinPounceSpeed, MaxPounceSpeed, FMath::Clamp(Charge01, 0.f, 1.f));
	}
	else
	{
		// steep leaps get more top speed, eased in (squared) so flat and medium jumps stay as they were
		const float Steep = FMath::Square(FMath::Clamp((ElevDeg - (float)LaunchElevationRange.X) / FMath::Max(1.f, (float)(LaunchElevationRange.Y - LaunchElevationRange.X)), 0.f, 1.f));
		const float TopSpeed = FMath::Lerp(MaxLaunchSpeed, MaxLaunchSpeedSteep, Steep);
		Speed = FMath::Lerp(MinLaunchSpeed, TopSpeed, FMath::Clamp(Charge01, 0.f, 1.f));
	}
	const float Elev = FMath::DegreesToRadians(ElevDeg);
	FVector V = AimDirection() * (Speed * FMath::Cos(Elev)) + FVector(0.f, 0.f, Speed * FMath::Sin(Elev));
	if (Move->IsMovingOnGround())
	{
		// a jump from a walk or a run starts with that speed: it adds to the leap's forward travel
		V += FVector(Move->Velocity.X, Move->Velocity.Y, 0.f) * MomentumCarry;
	}
	return V;
}

bool UCatJumpComponent::BeginCharge()
{
	ACatCharacter* C = Cat();
	if (!C || bMantling || bAnticipating)
	{
		return false;
	}
	// crouched, the same charge makes a pounce (see ChargedLaunchVelocity); a press in the air starts charging too: the jump goes off when Space is released on the ground
	bCharging = true;
	ChargeHeld = 0.f;
	bHasTrajectory = false;
	return true;
}

bool UCatJumpComponent::ReleaseCharge()
{
	if (!bCharging)
	{
		return false;
	}
	const float Charge = GetCharge01();
	CancelCharge();
	return LaunchCharged(Charge);
}

void UCatJumpComponent::CancelCharge()
{
	SetChargePose(false);
	bCharging = false;
	ChargeHeld = 0.f;
	bHasTrajectory = false;
	Trajectory.Reset();
	TrajectoryEnd = ECatJumpPathEnd::None;
}

bool UCatJumpComponent::RequestJump()
{
	return LaunchCharged(0.f);
}

bool UCatJumpComponent::LaunchCharged(float Charge01)
{
	ACatCharacter* C = Cat();
	if (!C || bMantling || bAnticipating || !C->GetCharacterMovement()->IsMovingOnGround())
	{
		return false;
	}
	const FVector V = ChargedLaunchVelocity(Charge01);
	const FVector Dir = V.GetSafeNormal2D();
	if (!Dir.IsNearlyZero())
	{
		C->SetActorRotation(FRotator(0.f, Dir.Rotation().Yaw, 0.f));
	}
	bTargetIsPerch = false;
	NumChargedJumps++;
	if (C->bIsCrouched)
	{
		// a pounce stands up as it leaves when there is room (the movement component un-crouches before it applies
		// the launch, from the raised centre the prediction used); under a bed it stays low and flies crouched
		FVector Center; FCollisionShape Shape; float HalfH = 0.f;
		if (LaunchStance(Center, Shape, HalfH))
		{
			C->UnCrouch();
		}
		if (UCatAnimInstance* A = C->GetCatAnim())
		{
			A->PlayAction(ECatClip::Fight_Lunge_Pounce, 0.04f, 0.12f, 1.f);
		}
	}
	// ballistic: no air control or air friction, so the cat flies exactly the predicted path
	Launch(V, true);
	return true;
}

bool UCatJumpComponent::LaunchStance(FVector& OutCenter, FCollisionShape& OutShape, float& OutHalfH) const
{
	const ACatCharacter* C = Cat();
	const UCapsuleComponent* Cap = C->GetCapsuleComponent();
	OutCenter = C->GetActorLocation();
	OutShape = Cap->GetCollisionShape();
	OutHalfH = Cap->GetScaledCapsuleHalfHeight();
	if (!C->bIsCrouched || !GetWorld())
	{
		return false;
	}
	// the standing capsule, its base where the crouched one's is - free of everything?
	const float StandHalf = C->GetDefaultHalfHeight();
	const FVector StandCenter = OutCenter + FVector(0.f, 0.f, StandHalf - OutHalfH);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatPounceStand), false, C);
	FCollisionResponseParams R;
	Cap->InitSweepCollisionParams(Q, R);
	const FCollisionShape Stand = FCollisionShape::MakeCapsule(ACatCharacter::StandRadius - 0.5f, StandHalf - 0.5f);
	if (GetWorld()->OverlapBlockingTestByChannel(StandCenter, FQuat::Identity, Cap->GetCollisionObjectType(), Stand, Q, R))
	{
		return false;
	}
	OutCenter = StandCenter;
	OutShape = FCollisionShape::MakeCapsule(ACatCharacter::StandRadius, StandHalf);
	OutHalfH = StandHalf;
	return true;
}

void UCatJumpComponent::SetChargePose(bool bOn)
{
	if (bOn == bChargePose)
	{
		return;
	}
	bChargePose = bOn;
	UCatAnimInstance* A = Cat() ? Cat()->GetCatAnim() : nullptr;
	if (!A)
	{
		return;
	}
	if (bOn)
	{
		// coil into the take-off crouch over 0.3 s and hold it until Space is released
		const float Len = A->GetClipLength(ECatClip::Jump_Anticipation);
		if (A->PlayAction(ECatClip::Jump_Anticipation, 0.08f, 0.12f, Len > 0.f ? Len / 0.3f : 1.f) > 0.f)
		{
			A->HoldAction();
		}
	}
	else if (A->GetActionClip() == ECatClip::Jump_Anticipation)
	{
		A->StopAction(0.12f);
	}
}

void UCatJumpComponent::UpdateCharge(float Dt)
{
	ACatCharacter* C = Cat();
	UCharacterMovementComponent* Move = C->GetCharacterMovement();
	ChargeHeld += Dt;
	// the release was lost (paused, menu or selection took the input): drop the charge rather than jump later
	if (const APlayerController* PC = Cast<APlayerController>(C->GetController()))
	{
		if (!PC->IsInputKeyDown(EKeys::SpaceBar))
		{
			CancelCharge();
			return;
		}
	}
	bHasTrajectory = Move->IsMovingOnGround() && !bMantling;
	if (!bHasTrajectory)
	{
		SetChargePose(false);
		return;
	}
	PredictTrajectory(ChargedLaunchVelocity(GetCharge01()));
	// standing still: coil and turn to the aim; on the move the gait keeps going so the jump leaves from a run
	const bool bStanding = Move->Velocity.Size2D() < 40.f && Move->GetCurrentAcceleration().IsNearlyZero();
	SetChargePose(bStanding && !C->bIsCrouched); // crouched, the stalk pose is already the coil
	if (bStanding)
	{
		const FRotator Want(0.f, AimDirection().Rotation().Yaw, 0.f);
		C->SetActorRotation(FMath::RInterpTo(C->GetActorRotation(), Want, Dt, 10.f));
	}
}

void UCatJumpComponent::PredictTrajectory(const FVector& V)
{
	Trajectory.Reset();
	TrajectoryEnd = ECatJumpPathEnd::None;
	TrajectoryEndNormal = FVector::UpVector;
	ACatCharacter* C = Cat();
	UWorld* W = GetWorld();
	if (!C || !W)
	{
		return;
	}
	const UCharacterMovementComponent* Move = C->GetCharacterMovement();
	const UCapsuleComponent* Cap = C->GetCapsuleComponent();
	// the capsule the flight will have: a pounce stands up as it leaves (when there is room)
	FVector Start; FCollisionShape Shape; float HalfH = 0.f;
	LaunchStance(Start, Shape, HalfH);
	const FVector Down(0.f, 0.f, HalfH);
	// sweep the cat's own capsule with the movement component's channel and responses, as the real flight will
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatJumpPredict), false, C);
	FCollisionResponseParams R;
	Cap->InitSweepCollisionParams(Q, R);
	const ECollisionChannel Channel = Cap->GetCollisionObjectType();
	const float GZ = Move->GetGravityZ();
	FVector Prev = Start;
	Trajectory.Add(Start - Down);
	constexpr float Step = 1.f / 30.f;
	const int32 Steps = FMath::CeilToInt(PredictTime / Step);
	for (int32 I = 1; I <= Steps; ++I)
	{
		const float T = Step * (float)I;
		const FVector P = Start + V * T + FVector(0.f, 0.f, 0.5f * GZ * T * T);
		FHitResult Hit;
		if (W->SweepSingleByChannel(Hit, Prev, P, FQuat::Identity, Channel, Shape, Q, R) && !Hit.bStartPenetrating)
		{
			Trajectory.Add(Hit.Location - Down);
			TrajectoryEnd = Move->IsWalkable(Hit) ? ECatJumpPathEnd::Landing : ECatJumpPathEnd::Blocked;
			TrajectoryEndNormal = Hit.ImpactNormal;
			return;
		}
		Trajectory.Add(P - Down);
		Prev = P;
	}
}

// ---- exact jumps (AI, verification), fight moves, mantle ----------------------------------------------------

bool UCatJumpComponent::JumpToLocation(const FVector& TargetFeet, bool bSkipAnticipation)
{
	ACatCharacter* C = Cat();
	if (!C || bMantling)
	{
		return false;
	}
	const FVector Feet = FeetLocation();
	FVector V = FVector::ZeroVector; float T = 0.f, Apex = 0.f;
	bool bOk = false;
	const float Dist = FVector::Dist2D(Feet, TargetFeet);
	const float Clears[] = { 18.f, 26.f, 34.f, 42.f, 60.f };
	for (float H : Clears)
	{
		const float HH = H + FMath::Clamp(Dist * 0.04f, 0.f, 12.f);
		if (SolveBallistic(Feet, TargetFeet, CatGravity_Static(), HH, V, T, Apex) && IsArcClear(Feet, V, T))
		{
			PendingClearHeight = HH;
			bOk = true;
			break;
		}
	}
	if (!bOk)
	{
		PendingClearHeight = 42.f;
		bOk = SolveBallistic(Feet, TargetFeet, CatGravity_Static(), 42.f, V, T, Apex);
	}
	if (!bOk)
	{
		return false;
	}
	LastTargetFeet = TargetFeet;
	NumPerchJumps++;
	bTargetIsPerch = true;
	PendingVelocity = V;
	bPendingBallistic = true;
	C->FaceLocation(TargetFeet);
	if (bSkipAnticipation)
	{
		Launch(V, true);
		return true;
	}
	bAnticipating = true;
	AnticipationLeft = TargetFeet.Z - Feet.Z > 60.f ? 0.16f : 0.1f;
	if (UCatAnimInstance* A = C->GetCatAnim())
	{
		A->PlayAction(ECatClip::Jump_Anticipation, 0.05f, 0.06f, A->GetClipLength(ECatClip::Jump_Anticipation) / FMath::Max(0.08f, AnticipationLeft + 0.06f));
	}
	return true;
}

bool UCatJumpComponent::DodgeHop(const FVector& Direction)
{
	ACatCharacter* C = Cat();
	if (!C || !C->GetCharacterMovement()->IsMovingOnGround() || bMantling)
	{
		return false;
	}
	const FVector D = Direction.GetSafeNormal2D();
	bTargetIsPerch = false;
	Launch(D * 430.f + FVector(0, 0, 240.f), false);
	if (UCatAnimInstance* A = C->GetCatAnim())
	{
		A->PlayAction(ECatClip::Fight_Dodge_Hop, 0.04f, 0.1f, 1.1f);
	}
	return true;
}

bool UCatJumpComponent::Pounce(const FVector& Direction, float Distance)
{
	ACatCharacter* C = Cat();
	if (!C || !C->GetCharacterMovement()->IsMovingOnGround() || bMantling)
	{
		return false;
	}
	if (C->bIsCrouched)
	{
		C->UnCrouch();
	}
	const FVector Feet = FeetLocation();
	FVector Target = Feet + Direction.GetSafeNormal2D() * Distance;
	// land on whatever floor is there
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatPounce), false, C);
	if (GetWorld()->LineTraceSingleByChannel(Hit, Target + FVector(0, 0, 60), Target - FVector(0, 0, 120), ECC_Visibility, Q))
	{
		Target = Hit.ImpactPoint;
	}
	FVector V = FVector::ZeroVector; float T = 0.f, Apex = 0.f;
	if (!SolveBallistic(Feet, Target, CatGravity_Static(), 28.f, V, T, Apex))
	{
		return false;
	}
	bTargetIsPerch = false;
	C->FaceLocation(Target);
	Launch(V, true);
	if (UCatAnimInstance* A = C->GetCatAnim())
	{
		A->PlayAction(ECatClip::Fight_Lunge_Pounce, 0.04f, 0.12f, 1.f);
	}
	return true;
}

void UCatJumpComponent::Launch(const FVector& Velocity, bool bBallistic)
{
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	UCharacterMovementComponent* Move = C->GetCharacterMovement();
	bInBallistic = bBallistic;
	if (bBallistic)
	{
		Move->AirControl = 0.f;
		Move->BrakingDecelerationFalling = 0.f;
		Move->FallingLateralFriction = 0.f;
	}
	else
	{
		Move->AirControl = SavedAirControl;
	}
	C->LaunchCharacter(Velocity, true, true);
	AirTime = 0.f;
	if (UCatAnimInstance* A = C->GetCatAnim())
	{
		if (A->GetActionClip() != ECatClip::Fight_Lunge_Pounce && A->GetActionClip() != ECatClip::Fight_Dodge_Hop)
		{
			A->PlayAction(ECatClip::Jump_Takeoff, 0.05f, 0.18f, 1.25f);
		}
	}
	C->PlayVoice(ECatVoice::Whoosh, 0.25f);
}

void UCatJumpComponent::NotifyLanded(const FHitResult& Hit)
{
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	UCharacterMovementComponent* Move = C->GetCharacterMovement();
	Move->AirControl = SavedAirControl;
	Move->BrakingDecelerationFalling = SavedBrakingFalling;
	Move->FallingLateralFriction = SavedLateralFriction;
	const bool bWasBallistic = bInBallistic;
	bInBallistic = false;
	bool bOnPerch = false;
	if (bTargetIsPerch && bWasBallistic)
	{
		const FVector Feet = FeetLocation();
		bOnPerch = FVector::Dist2D(Feet, LastTargetFeet) < 40.f && FMath::Abs(Feet.Z - LastTargetFeet.Z) < 20.f;
		NumPerchLandings += bOnPerch ? 1 : 0;
	}
	bTargetIsPerch = false;
	OnLanded.Broadcast(bOnPerch);
}

bool UCatJumpComponent::TryMantle()
{
	ACatCharacter* C = Cat();
	UWorld* W = GetWorld();
	if (!C || !W)
	{
		return false;
	}
	const UCharacterMovementComponent* Move = C->GetCharacterMovement();
	FVector Fwd = Move->Velocity.GetSafeNormal2D();
	if (Fwd.IsNearlyZero())
	{
		Fwd = C->GetActorForwardVector().GetSafeNormal2D();
	}
	const FVector Feet = FeetLocation();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatMantle), false, C);
	FHitResult Wall;
	const FVector Chest = Feet + FVector(0, 0, 14.f);
	if (!W->LineTraceSingleByChannel(Wall, Chest, Chest + Fwd * 28.f, ECC_Visibility, Q) || Wall.ImpactNormal.Z > 0.4f)
	{
		return false;
	}
	FHitResult Ledge;
	const FVector Top = Wall.ImpactPoint + Fwd * 12.f;
	if (!W->LineTraceSingleByChannel(Ledge, FVector(Top.X, Top.Y, Feet.Z + MantleMaxHeight + 20.f), FVector(Top.X, Top.Y, Feet.Z - 2.f), ECC_Visibility, Q))
	{
		return false;
	}
	const float H = Ledge.ImpactPoint.Z - Feet.Z;
	if (Ledge.ImpactNormal.Z < MinNormalZ || H < 4.f || H > MantleMaxHeight || Ledge.bStartPenetrating)
	{
		return false;
	}
	const float HalfH = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	const FVector End = Ledge.ImpactPoint + Fwd * 10.f + FVector(0, 0, HalfH + 1.f);
	if (W->OverlapBlockingTestByChannel(End, FQuat::Identity, ECC_Pawn, C->GetCapsuleComponent()->GetCollisionShape(-1.f), Q))
	{
		return false;
	}
	bMantling = true;
	MantleT = 0.f;
	MantleStart = C->GetActorLocation();
	MantleEnd = End;
	C->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	C->GetCharacterMovement()->Velocity = FVector::ZeroVector;
	bInBallistic = false;
	if (UCatAnimInstance* A = C->GetCatAnim())
	{
		A->PlayAction(ECatClip::Ledge_Mantle_Pullup, 0.04f, 0.1f, A->GetClipLength(ECatClip::Ledge_Mantle_Pullup) / 0.36f);
	}
	return true;
}

void UCatJumpComponent::UpdateMantle(float Dt)
{
	ACatCharacter* C = Cat();
	MantleT += Dt / FMath::Max(0.05f, MantleDuration);
	const float T = FMath::Clamp(MantleT, 0.f, 1.f);
	const float Up = FMath::InterpEaseOut(0.f, 1.f, FMath::Clamp(T / 0.6f, 0.f, 1.f), 2.f);
	const float Fw = FMath::InterpEaseInOut(0.f, 1.f, FMath::Clamp((T - 0.35f) / 0.65f, 0.f, 1.f), 2.f);
	const FVector P(FMath::Lerp(MantleStart.X, MantleEnd.X, Fw), FMath::Lerp(MantleStart.Y, MantleEnd.Y, Fw), FMath::Lerp(MantleStart.Z, MantleEnd.Z, Up));
	if (CatCollision::FixesEnabled())
	{
		// Swept: only the end pose was checked for room, and the pull-up path can cross a railing, a sill or a pane.
		// A blocked step stops at the contact and the next frame carries on from there.
		C->SetActorLocation(P, true, nullptr, ETeleportType::None);
		if (T >= 1.f && FVector::DistSquared(C->GetActorLocation(), MantleEnd) > 1.f)
		{
			C->SetActorLocation(MantleEnd, true, nullptr, ETeleportType::None);
		}
	}
	else
	{
		C->SetActorLocation(P, false, nullptr, ETeleportType::None);
	}
	if (T >= 1.f)
	{
		bMantling = false;
		C->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		C->GetCharacterMovement()->AirControl = SavedAirControl;
	}
}

void UCatJumpComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(Dt, TickType, ThisTickFunction);
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	UCharacterMovementComponent* Move = C->GetCharacterMovement();
	if (bMantling)
	{
		UpdateMantle(Dt);
	}
	else if (bAnticipating)
	{
		AnticipationLeft -= Dt;
		if (AnticipationLeft <= 0.f)
		{
			bAnticipating = false;
			if (Move->IsMovingOnGround())
			{
				if (bPendingBallistic)
				{
					// re-solve from the actual current feet position for exactness
					FVector V = FVector::ZeroVector; float T = 0.f, Apex = 0.f;
					if (SolveBallistic(FeetLocation(), LastTargetFeet, CatGravity_Static(), PendingClearHeight, V, T, Apex))
					{
						PendingVelocity = V;
					}
				}
				Launch(PendingVelocity, bPendingBallistic);
			}
		}
	}
	if (!bMantling && Move->IsFalling())
	{
		AirTime += Dt;
		if (AirTime > 0.06f && Move->Velocity.Z < 220.f && (!bInBallistic || AirTime > 0.25f))
		{
			TryMantle();
		}
	}
	if (bCharging)
	{
		UpdateCharge(Dt);
	}
}
