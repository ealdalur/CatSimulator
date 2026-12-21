#include "CatJumpComponent.h"
#include "CatCharacter.h"
#include "CatAnimInstance.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "Engine/World.h"
#include "CollisionQueryParams.h"
#include "DrawDebugHelpers.h"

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
	if (C->IsPlayerCat() && C->GetController())
	{
		const FRotator R(0.f, C->GetController()->GetControlRotation().Yaw, 0.f);
		return R.Vector();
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

bool UCatJumpComponent::ProbePerchAt(const FVector& FeetStart, const FVector& Probe, FCatPerchCandidate& Out) const
{
	UWorld* W = GetWorld();
	const ACatCharacter* C = Cat();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatPerchProbe), true, C);
	const float Bottom = FeetStart.Z + MinGain;
	float Z = FeetStart.Z + MaxGain + 30.f;
	for (int32 Iter = 0; Iter < 8 && Z > Bottom; ++Iter)
	{
		FHitResult Hit;
		if (!W->LineTraceSingleByChannel(Hit, FVector(Probe.X, Probe.Y, Z), FVector(Probe.X, Probe.Y, Bottom), ECC_Visibility, Q))
		{
			return false;
		}
		const float Gain = Hit.ImpactPoint.Z - FeetStart.Z;
		if (Hit.ImpactNormal.Z >= MinNormalZ && Gain <= MaxGain && Gain >= MinGain)
		{
			// overhead clearance
			const FVector Base = Hit.ImpactPoint + FVector(0, 0, 9.f);
			const bool bBlocked = W->SweepTestByChannel(Base, Base + FVector(0, 0, FMath::Max(1.f, MinClearance - 8.f)), FQuat::Identity,
				ECC_Visibility, FCollisionShape::MakeSphere(8.f), Q);
			if (!bBlocked)
			{
				Out.bValid = true;
				Out.Location = Hit.ImpactPoint;
				Out.Normal = Hit.ImpactNormal;
				Out.Gain = Gain;
				Out.Component = Hit.GetComponent();
				return true;
			}
		}
		Z = Hit.ImpactPoint.Z - 1.5f;
	}
	return false;
}

FCatPerchCandidate UCatJumpComponent::ScanForPerch(const FVector& Aim) const
{
	FCatPerchCandidate Best;
	const ACatCharacter* C = Cat();
	if (!C || !GetWorld())
	{
		return Best;
	}
	const FVector Feet = FeetLocation();
	float CamPitch = 0.f;
	if (C->IsPlayerCat() && C->GetController())
	{
		CamPitch = FRotator::NormalizeAxis(C->GetController()->GetControlRotation().Pitch);
	}
	const float PitchBias = FMath::Sin(FMath::DegreesToRadians(FMath::Clamp(CamPitch, -65.f, 75.f)));
	static const float Yaws[] = { 0.f, -11.f, 11.f, -22.f, 22.f };
	static const float Dists[] = { 45.f, 75.f, 110.f, 150.f, 190.f, 225.f, 260.f };
	for (float YawOff : Yaws)
	{
		if (FMath::Abs(YawOff) > ScanHalfAngleDeg + 0.1f)
		{
			continue;
		}
		const FVector Dir = Aim.RotateAngleAxis(YawOff, FVector::UpVector).GetSafeNormal2D();
		for (float D : Dists)
		{
			if (D > MaxReach)
			{
				continue;
			}
			FCatPerchCandidate Cand;
			if (!ProbePerchAt(Feet, Feet + Dir * D, Cand))
			{
				continue;
			}
			const bool bElevated = Cand.Gain >= ElevatedThreshold || Cand.Gain <= -40.f;
			if (!bElevated)
			{
				continue;
			}
			FVector V = FVector::ZeroVector; float T = 0.f, Apex = 0.f;
			if (!SolveBallistic(Feet, Cand.Location, CatGravity_Static(), 26.f, V, T, Apex))
			{
				continue;
			}
			bool bClear = IsArcClear(Feet, V, T);
			if (!bClear && SolveBallistic(Feet, Cand.Location, CatGravity_Static(), 42.f, V, T, Apex))
			{
				bClear = IsArcClear(Feet, V, T);
			}
			if (!bClear)
			{
				continue;
			}
			Cand.Score = 100.f + Cand.Gain * (0.15f + 0.6f * PitchBias) - FMath::Abs(YawOff) * 1.2f - D * 0.08f;
			if (!Best.bValid || Cand.Score > Best.Score)
			{
				Best = Cand;
			}
		}
	}
	return Best;
}

bool UCatJumpComponent::RequestJump()
{
	ACatCharacter* C = Cat();
	if (!C || bAnticipating || bMantling)
	{
		return false;
	}
	UCharacterMovementComponent* Move = C->GetCharacterMovement();
	if (!Move->IsMovingOnGround())
	{
		return false;
	}
	if (C->bIsCrouched)
	{
		// lunge pounce from crouch
		return Pounce(AimDirection(), 210.f);
	}
	if (C->IsPlayerCat())
	{
		Perch = ScanForPerch(AimDirection());
	}
	if (Perch.bValid)
	{
		return JumpToLocation(Perch.Location);
	}
	// responsive free athletic leap
	const FVector V2D = Move->Velocity.GetSafeNormal2D() * FMath::Max(Move->Velocity.Size2D(), 60.f);
	PendingVelocity = FVector(V2D.X, V2D.Y, FreeJumpZVelocity);
	bPendingBallistic = false;
	bTargetIsPerch = false;
	bAnticipating = true;
	AnticipationLeft = 0.05f;
	if (UCatAnimInstance* A = C->GetCatAnim())
	{
		A->PlayAction(ECatClip::Jump_Anticipation, 0.04f, 0.05f, A->GetClipLength(ECatClip::Jump_Anticipation) / 0.12f);
	}
	return true;
}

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
	C->SetActorLocation(P, false, nullptr, ETeleportType::None);
	if (T >= 1.f)
	{
		bMantling = false;
		C->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		C->GetCharacterMovement()->AirControl = SavedAirControl;
	}
}

void UCatJumpComponent::UpdateRing()
{
	ACatCharacter* C = Cat();
	if (!C || !C->LandingRing)
	{
		return;
	}
	const bool bShow = C->IsPlayerCat() && Perch.bValid && C->GetCharacterMovement()->IsMovingOnGround() && !bAnticipating;
	C->LandingRing->SetVisibility(bShow);
	if (bShow)
	{
		C->LandingRing->SetWorldLocationAndRotation(Perch.Location + Perch.Normal * 0.6f, FRotationMatrix::MakeFromZ(Perch.Normal).ToQuat());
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
		UpdateRing();
		return;
	}
	if (bAnticipating)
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
	if (Move->IsFalling())
	{
		AirTime += Dt;
		if (AirTime > 0.06f && Move->Velocity.Z < 220.f && (!bInBallistic || AirTime > 0.25f))
		{
			TryMantle();
		}
	}
	if (bScanEnabled && C->IsPlayerCat() && Move->IsMovingOnGround() && !bAnticipating)
	{
		ScanTimer -= Dt;
		if (ScanTimer <= 0.f)
		{
			ScanTimer = 0.1f;
			Perch = ScanForPerch(AimDirection());
		}
	}
	else if (!Move->IsMovingOnGround())
	{
		Perch.bValid = false;
	}
	UpdateRing();
}
