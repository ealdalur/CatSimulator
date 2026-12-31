#include "CatSpringArmComponent.h"
#include "CatCharacter.h"
#include "CatTypes.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GroomComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"

UCatSpringArmComponent::UCatSpringArmComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

ACatCharacter* UCatSpringArmComponent::Cat() const
{
	return Cast<ACatCharacter>(GetOwner());
}

bool UCatSpringArmComponent::IsAutoMode() const
{
	const UWorld* W = GetWorld();
	return W && W->GetTimeSeconds() - LastLookTime > AutoAfter;
}

void UCatSpringArmComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	ACatCharacter* C = Cat();
	if (CatMotion::FixesEnabled() && C && DeltaTime > 0.f)
	{
		// Step smoothing: a sudden height change the capsule's own motion cannot explain (a kerb or a step snapped up or
		// down in one frame) goes into an offset that glides back to zero. Slopes, stair ramps and jumps pass straight
		// through, so the camera never trails the cat on a long climb.
		const FVector Here = GetComponentLocation();
		const UCharacterMovementComponent* M = C->GetCharacterMovement();
		const bool bWalking = M && M->IsMovingOnGround();
		if (!bHeightInit)
		{
			bHeightInit = true;
			SmoothZ = 0.f;
			SmoothZVel = 0.f;
		}
		else if (bWalking && bWasWalking)
		{
			const float DZ = (float)(Here.Z - LastPivot.Z);
			const float DXY = (float)FVector::Dist2D(Here, LastPivot);
			if (FMath::Abs(DZ) > 3.f && FMath::Abs(DZ) > 2.f * DXY && FMath::Abs(DZ) < 60.f)
			{
				SmoothZ -= DZ;
			}
		}
		const float W = bWalking ? HeightOmegaGround : HeightOmegaAir;
		const float Acc = W * W * (0.f - SmoothZ) - 2.f * W * SmoothZVel;
		SmoothZVel += Acc * DeltaTime;
		SmoothZ = FMath::Clamp(SmoothZ + SmoothZVel * DeltaTime, -HeightMaxLag, HeightMaxLag);
		LastPivot = Here;
		bWasWalking = bWalking;

		// the boom's origin over the cat's head, as far as there is room above it
		UWorld* World = GetWorld();
		FCollisionQueryParams Q(SCENE_QUERY_STAT(CatCamPivot), false, C);
		float LiftWant = PivotLift;
		FHitResult Up;
		if (World->SweepSingleByChannel(Up, Here, Here + FVector(0.f, 0.f, PivotLift + ProbeSize), FQuat::Identity, ProbeChannel, FCollisionShape::MakeSphere(ProbeSize), Q))
		{
			LiftWant = FMath::Clamp((float)Up.Distance - ProbeSize - 1.f, 0.f, PivotLift);
		}
		Lift = LiftWant < Lift ? LiftWant : FMath::FInterpTo(Lift, LiftWant, DeltaTime, 6.f);
		TargetOffset = FVector(0.f, 0.f, SmoothZ + Lift);

		// Swing over what blocks the boom: the smallest upward tilt that clears it, from where the cat will be a moment from
		// now (so it starts before the obstruction arrives); up quickly, back down slowly. Nothing clears (a tall wall):
		// no swing, the boom shortens as usual.
		// pitch as -180..180: the control rotation keeps a downward look as 3xx degrees, and a clamp or a floor on that
		// raw value flips the view
		FRotator View = C->GetViewRotation().GetNormalized();
		const float Now = World->GetTimeSeconds();
		if (bHasLastView)
		{
			const FRotator D = (View - LastView).GetNormalized();
			if (FMath::Abs(D.Yaw) + FMath::Abs(D.Pitch) > 0.05f)
			{
				// the player is steering: hand any swing over to the control rotation, so the view does not jump
				LastLookTime = Now;
				if (Swing > 0.05f)
				{
					if (APlayerController* PC = Cast<APlayerController>(C->GetController()))
					{
						FRotator CR = View;
						CR.Pitch = FRotator::NormalizeAxis(View.Pitch - Swing);
						if (PC->PlayerCameraManager)
						{
							CR.Pitch = FMath::Clamp(CR.Pitch, PC->PlayerCameraManager->ViewPitchMin, PC->PlayerCameraManager->ViewPitchMax);
						}
						PC->SetControlRotation(CR);
						View = CR;
					}
					Swing = 0.f;
				}
			}
		}
		LastView = View;
		bHasLastView = true;
		const bool bAuto = IsAutoMode() && M && M->Velocity.Size2D() > 40.f;
		bAutoNow = bAuto;
		FVector Ahead = M ? M->Velocity * LookAhead : FVector::ZeroVector;
		Ahead.Z = 0.f;
		Ahead = Ahead.GetClampedToMaxSize(60.f);
		if (bWalking && M->CurrentFloor.IsWalkableFloor() && M->CurrentFloor.HitResult.ImpactNormal.Z > 0.2f)
		{
			// along the floor: down a stair ramp the cat will be lower, not out over the steps
			const FVector N = M->CurrentFloor.HitResult.ImpactNormal;
			Ahead.Z = -(Ahead.X * N.X + Ahead.Y * N.Y) / N.Z;
		}
		const FVector O = Here + TargetOffset + Ahead;
		float SwingWant = 0.f;
		if (bAuto && ClearFraction(O, View) < 0.9f)
		{
			for (float Off = 6.f; Off <= MaxSwingDeg + 0.1f; Off += 6.f)
			{
				FRotator R = View;
				R.Pitch = FMath::Max(-80.f, View.Pitch - Off);
				if (ClearFraction(O, R) >= 0.9f)
				{
					SwingWant = Off;
					break;
				}
			}
		}
		Swing = SwingWant > Swing ? FMath::FInterpTo(Swing, SwingWant, DeltaTime, 7.f) : FMath::FInterpTo(Swing, SwingWant, DeltaTime, 1.5f);
		FRotator R = View;
		R.Pitch = FMath::Max(-80.f, View.Pitch - Swing);
		// predictive pull-in: the boom as it will be blocked a moment from now, approached at a limited rate. Only while the
		// camera drives itself: under the player's hand the boom is exactly as long as the room behind the cat allows.
		const float Pred = bAuto ? ClearFraction(O, R) : 1.f;
		PreFrac = Pred < PreFrac ? FMath::FInterpConstantTo(PreFrac, Pred, DeltaTime, PreShortenRate) : FMath::FInterpTo(PreFrac, Pred, DeltaTime, RecoverSpeed);
		if (!bOwnRotation)
		{
			bOwnRotation = true;
			bUsePawnControlRotation = false;
			SetUsingAbsoluteRotation(true);
		}
		SetWorldRotation(R);
	}
	else
	{
		if (bOwnRotation)
		{
			bOwnRotation = false;
			bUsePawnControlRotation = true;
			SetUsingAbsoluteRotation(false);
			SetRelativeRotation(FRotator::ZeroRotator);
		}
		Lift = Swing = 0.f;
		PreFrac = 1.f;
		bHasLastView = false;
		TargetOffset = FVector::ZeroVector;
		bHeightInit = false;
		SmoothZ = SmoothZVel = 0.f;
		EaseFrac = 1.f;
		Rise = 0.f;
		SetCatHidden(false);
	}
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
}

FVector UCatSpringArmComponent::BlendLocations(const FVector& DesiredArmLocation, const FVector& TraceHitLocation, bool bHitSomething, float DeltaTime)
{
	if (!CatMotion::FixesEnabled())
	{
		return Super::BlendLocations(DesiredArmLocation, TraceHitLocation, bHitSomething, DeltaTime);
	}
	// PreviousArmOrigin is this frame's origin (the engine sets it before the trace)
	const FVector O = PreviousArmOrigin;
	const float Full = (float)FVector::Dist(DesiredArmLocation, O);
	if (Full < 1.f)
	{
		return bHitSomething ? TraceHitLocation : DesiredArmLocation;
	}
	const float HitFrac = FMath::Min(PreFrac, bHitSomething ? FMath::Clamp((float)FVector::Dist(TraceHitLocation, O) / Full, 0.f, 1.f) : 1.f);
	// in at once (never through the wall), back out gently (no pop when the obstruction slides out of the way)
	EaseFrac = HitFrac < EaseFrac ? HitFrac : FMath::FInterpTo(EaseFrac, HitFrac, DeltaTime, bAutoNow ? RecoverSpeed : RecoverSpeedSteer);
	return O + (DesiredArmLocation - O) * EaseFrac;
}

float UCatSpringArmComponent::ClearFraction(const FVector& Origin, const FRotator& Rot) const
{
	const FVector Cam = Origin - Rot.Vector() * TargetArmLength + FRotationMatrix(Rot).TransformVector(SocketOffset) - FVector(0.f, 0.f, Lift);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatCamSwing), false, GetOwner());
	FHitResult Hit;
	if (GetWorld()->SweepSingleByChannel(Hit, Origin, Cam, FQuat::Identity, ProbeChannel, FCollisionShape::MakeSphere(ProbeSize), Q))
	{
		return Hit.bStartPenetrating ? 0.f : (float)Hit.Time;
	}
	return 1.f;
}

void UCatSpringArmComponent::UpdateDesiredArmLocation(bool bDoTrace, bool bDoLocationLag, bool bDoRotationLag, float DeltaTime)
{
	// the origin was lifted by Lift (TargetOffset): lower the camera end by as much, straight down in the world (the socket
	// lives in the boom's tilted frame), so an unblocked camera sits exactly where the plain boom puts it, at any pitch
	const FVector Sock = SocketOffset;
	if (CatMotion::FixesEnabled())
	{
		SocketOffset = Sock - GetComponentQuat().UnrotateVector(FVector(0.f, 0.f, Lift));
	}
	Super::UpdateDesiredArmLocation(bDoTrace, bDoLocationLag, bDoRotationLag, DeltaTime);
	SocketOffset = Sock;
	ACatCharacter* C = Cat();
	if (!CatMotion::FixesEnabled() || !C)
	{
		return;
	}
	const FTransform ArmTM = GetComponentTransform();
	FVector Cam = ArmTM.TransformPosition(RelativeSocketLocation);
	FQuat CamRot = ArmTM.TransformRotation(RelativeSocketRotation);
	UWorld* W = GetWorld();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatCamKeepOut), false, C);
	const FCollisionShape Probe = FCollisionShape::MakeSphere(ProbeSize);
	auto Clearance = [C](const FVector& P) { return C->CameraClearanceAt(P); };

	// how far up the camera must go to be KeepOut from the body (the distance grows more slowly than the rise when the
	// camera is level with the cat, hence a few steps)
	float Need = 0.f;
	for (int32 K = 0; K < 4; ++K)
	{
		const float D = Clearance(Cam + FVector(0.f, 0.f, Need));
		if (D >= KeepOut)
		{
			break;
		}
		Need = FMath::Min(Need + (KeepOut - D), 70.f);
	}
	// fast up, slow down
	Rise = Need > Rise ? FMath::FInterpTo(Rise, Need, DeltaTime, 16.f) : FMath::FInterpTo(Rise, Need, DeltaTime, 3.f);
	if (Rise > 0.1f)
	{
		// never into a ceiling or a table top
		FHitResult Hit;
		float Up = Rise;
		if (W->SweepSingleByChannel(Hit, Cam, Cam + FVector(0.f, 0.f, Rise), FQuat::Identity, ProbeChannel, Probe, Q))
		{
			Up = FMath::Max(0.f, (float)Hit.Distance - 0.5f);
		}
		Cam.Z += Up;
		// tilt down onto the cat as the camera rises over it
		const FVector Aim = C->GetCapsuleComponent()->GetComponentLocation() + FVector(0.f, 0.f, 8.f);
		const FVector ToCat = Aim - Cam;
		if (!ToCat.IsNearlyZero())
		{
			// the view turns down onto the cat only while the player leaves the camera alone
			const float A = IsAutoMode() ? FMath::Clamp(Up / 25.f, 0.f, 1.f) : 0.f;
			CamRot = FQuat::Slerp(CamRot, ToCat.Rotation().Quaternion(), A * 0.85f).GetNormalized();
		}
		RelativeSocketLocation = ArmTM.InverseTransformPosition(Cam);
		RelativeSocketRotation = ArmTM.InverseTransformRotation(CamRot);
		UpdateChildTransforms();
	}
	LastClearance = Clearance(Cam);
	// the last resort: still inside the body (no room above), hide the cat from this camera; with a little hysteresis
	SetCatHidden(bHidingCat ? LastClearance < HideInside + 3.f : LastClearance < HideInside);
}

void UCatSpringArmComponent::SetCatHidden(bool bHide)
{
	if (bHide == bHidingCat)
	{
		return;
	}
	bHidingCat = bHide;
	if (ACatCharacter* C = Cat())
	{
		// owner-no-see: gone from the player's view only; the shadow stays
		if (C->GetMesh())
		{
			C->GetMesh()->SetOwnerNoSee(bHide);
		}
		if (C->FurComp)
		{
			C->FurComp->SetOwnerNoSee(bHide);
		}
	}
}
