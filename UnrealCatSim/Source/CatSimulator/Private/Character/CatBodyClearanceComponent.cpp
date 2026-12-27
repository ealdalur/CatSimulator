#include "CatBodyClearanceComponent.h"
#include "CatCharacter.h"
#include "CatCombatComponent.h"
#include "CatJumpComponent.h"
#include "CatSocialComponent.h"
#include "CatTypes.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "ReferenceSkeleton.h"

namespace CatBody
{
	constexpr float RumpSkin = 5.f;        // pelvis bone to the back of the haunches (reference pose)
	constexpr float MinPush = 0.25f;       // contacts shallower than this are left alone
	constexpr float AirWallMargin = 10.f;  // in the air, only obstacles reaching this far above the capsule top are walls
	constexpr float LandingWindow = 30.f;  // floor this close under a falling cat: it is landing, leave its body alone
	constexpr float EarMarginMax = 9.f;    // ear tips above the capsule top at most (crouched capsule)
	constexpr float TurnRate = 900.f;      // deg/s, faster than the movement component turns the cat back (720)
}

static TAutoConsoleVariable<int32> CVarCatStepHeadroom(
	TEXT("cat.StepHeadroom"), 1,
	TEXT("1: a low edge in front of the nose counts as a step only if a standing cat has headroom on top of it (an armchair's ")
	TEXT("front rail under the seat is a wall). 0: every edge below step height is a step (for comparisons)."));

UCatBodyClearanceComponent::UCatBodyClearanceComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

ACatCharacter* UCatBodyClearanceComponent::Cat() const
{
	return Cast<ACatCharacter>(GetOwner());
}

void UCatBodyClearanceComponent::BeginPlay()
{
	Super::BeginPlay();
	if (ACatCharacter* C = Cat())
	{
		// run after the movement component has moved the capsule this frame
		AddTickPrerequisiteComponent(C->GetCharacterMovement());
	}
	PlaceBodyShapes();
}

void UCatBodyClearanceComponent::MeasureBody(const USkeletalMesh* Mesh, const FTransform& MeshRelative, float StandHalfHeight)
{
	if (!Mesh)
	{
		return;
	}
	const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
	auto RefCS = [&Ref](int32 Bone)
	{
		FTransform T = FTransform::Identity;
		while (Bone != INDEX_NONE)
		{
			T = T * Ref.GetRefBonePose()[Bone];
			Bone = Ref.GetParentIndex(Bone);
		}
		return T.GetLocation();
	};
	// capsule-centre space: +X is the facing (FixMeshOrientation), Z = 0 at the capsule centre
	const FBoxSphereBounds B = Mesh->GetImportedBounds();
	float MaxX = -UE_BIG_NUMBER, MaxZ = -UE_BIG_NUMBER;
	for (int32 I = 0; I < 8; ++I)
	{
		const FVector Corner = B.Origin + B.BoxExtent * FVector(I & 1 ? 1.f : -1.f, I & 2 ? 1.f : -1.f, I & 4 ? 1.f : -1.f);
		const FVector P = MeshRelative.TransformPosition(Corner);
		MaxX = FMath::Max(MaxX, (float)P.X);
		MaxZ = FMath::Max(MaxZ, (float)P.Z);
	}
	NoseReach = FMath::Clamp(MaxX, 12.f, 40.f);
	EarTop = FMath::Clamp(MaxZ + StandHalfHeight, 2.f * StandHalfHeight, 2.f * StandHalfHeight + 15.f);
	const int32 Head = Ref.FindBoneIndex(TEXT("Head"));
	if (Head != INDEX_NONE)
	{
		HeadHeight = (float)MeshRelative.TransformPosition(RefCS(Head)).Z + StandHalfHeight;
	}
	const int32 Pelvis = Ref.FindBoneIndex(TEXT("Pelvis"));
	if (Pelvis != INDEX_NONE)
	{
		const FVector P = MeshRelative.TransformPosition(RefCS(Pelvis));
		RumpReach = FMath::Clamp((float)-P.X + CatBody::RumpSkin, RumpRadius, 30.f);
		RumpHeight = (float)P.Z + StandHalfHeight;
	}
	UE_LOG(LogCatSim, Log, TEXT("%s body: nose %.1f cm ahead of the capsule axis, rump %.1f behind, head %.1f / pelvis %.1f / ear tips %.1f cm above its bottom"),
		*GetNameSafe(GetOwner()), NoseReach, RumpReach, HeadHeight, RumpHeight, EarTop);
}

void UCatBodyClearanceComponent::GetBodySpheres(FCatBodySphere& OutHead, FCatBodySphere& OutRump) const
{
	if (const ACatCharacter* C = Cat())
	{
		GetBodySpheresFacing(C->GetActorForwardVector().GetSafeNormal2D(), OutHead, OutRump);
	}
}

void UCatBodyClearanceComponent::GetBodySpheresFacing(const FVector& Fwd, FCatBodySphere& OutHead, FCatBodySphere& OutRump) const
{
	const ACatCharacter* C = Cat();
	const UCapsuleComponent* Cap = C ? C->GetCapsuleComponent() : nullptr;
	if (!Cap)
	{
		return;
	}
	const float Half = Cap->GetScaledCapsuleHalfHeight();
	const FVector Bottom = Cap->GetComponentLocation() - FVector(0.f, 0.f, Half);
	// Each sphere stays within the capsule's own height (a crouched cat fits where its capsule fits: under the bed),
	// so it starts inside the capsule on the axis and only its sweep outwards can meet anything.
	auto Make = [&](float Reach, float Height, float Radius, float Sign, FCatBodySphere& S)
	{
		S.Radius = FMath::Min(Radius, Half);
		const float Z = FMath::Clamp(Height, S.Radius, 2.f * Half - S.Radius);
		S.Start = Bottom + FVector(0.f, 0.f, Z);
		S.End = S.Start + Fwd * (Sign * FMath::Max(0.f, Reach - S.Radius));
	};
	Make(NoseReach, HeadHeight, HeadRadius, 1.f, OutHead);
	Make(RumpReach, RumpHeight, RumpRadius, -1.f, OutRump);
}

bool UCatBodyClearanceComponent::ShouldResolve() const
{
	const ACatCharacter* C = Cat();
	const UCharacterMovementComponent* Move = C->GetCharacterMovement();
	if (C->IsSelectionStaged() || C->IsAuditPosed() || C->IsMovementLocked())
	{
		return false;
	}
	if (!Move->IsMovingOnGround() && !Move->IsFalling())
	{
		return false;
	}
	switch (C->GetPosture())
	{
	case ECatPosture::Locomotion:
	case ECatPosture::Crouch:
	case ECatPosture::Airborne:
		break;
	default:
		return false; // sitting, loafing, dancing, cuddling, fighting, knocked down, mantling: placed on purpose
	}
	if ((C->CombatComp && C->CombatComp->IsInFight()) || (C->SocialComp && C->SocialComp->IsBusy()) || (C->JumpComp && C->JumpComp->IsMantling()))
	{
		return false;
	}
	return true;
}

void UCatBodyClearanceComponent::WorldQuery(FCollisionQueryParams& Q, FCollisionResponseParams& R) const
{
	// what blocks the cat's capsule blocks its body, except swattable props: the capsule shoves those, the nose does not
	// stop at them
	const ACatCharacter* C = Cat();
	C->GetCapsuleComponent()->InitSweepCollisionParams(Q, R);
	Q.AddIgnoredActor(C);
	R.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
}

bool UCatBodyClearanceComponent::IsTallObstacle(const FHitResult& Hit, const FVector& Dir, const FVector& Axis, float BottomZ) const
{
	const ACatCharacter* C = Cat();
	const UCharacterMovementComponent* Move = C->GetCharacterMovement();
	const float Half = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	// walking: anything the capsule can step onto is a step; in the air: anything the cat may still land on
	const float Z = BottomZ + (Move->IsFalling() ? 2.f * Half + CatBody::AirWallMargin : Move->MaxStepHeight + 2.f);
	if (Hit.ImpactPoint.Z >= Z)
	{
		return true;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatBodyTall), false, C);
	FCollisionResponseParams R;
	WorldQuery(Q, R);
	const ECollisionChannel Ch = C->GetCapsuleComponent()->GetCollisionObjectType();
	const FVector From(Axis.X, Axis.Y, Z);
	const FVector To = FVector(Hit.ImpactPoint.X, Hit.ImpactPoint.Y, Z) + Dir * 4.f;
	if (GetWorld()->LineTraceTestByChannel(From, To, Ch, Q, R))
	{
		return true;
	}
	if (Move->IsFalling() || CVarCatStepHeadroom.GetValueOnGameThread() == 0)
	{
		return false;
	}
	// A low edge is a step only if a standing cat has headroom on top of it: a stair tread has, an armchair's front rail
	// under its seat has not (the capsule stops at the seat and the nose stays in the rail).
	const FVector Over = FVector(Hit.ImpactPoint.X, Hit.ImpactPoint.Y, Z) + Dir * 2.f;
	FHitResult Top;
	if (!GetWorld()->LineTraceSingleByChannel(Top, Over, FVector(Over.X, Over.Y, BottomZ - 1.f), Ch, Q, R) || Top.bStartPenetrating)
	{
		return false; // nothing to stand on there: leave it to the capsule
	}
	const FVector Up = Top.ImpactPoint + FVector(0.f, 0.f, 1.f);
	return GetWorld()->LineTraceTestByChannel(Up, Up + FVector(0.f, 0.f, 2.f * Half), Ch, Q, R);
}

bool UCatBodyClearanceComponent::HasFloorUnder(const FVector& Centre, float Below) const
{
	const ACatCharacter* C = Cat();
	const UCharacterMovementComponent* Move = C->GetCharacterMovement();
	const float R = FMath::Max(2.f, C->GetCapsuleComponent()->GetScaledCapsuleRadius() - Move->PerchRadiusThreshold);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatBodyFloor), false, C);
	FCollisionResponseParams RP;
	WorldQuery(Q, RP);
	FHitResult H;
	return GetWorld()->SweepSingleByChannel(H, Centre, Centre - FVector(0.f, 0.f, Below), FQuat::Identity,
		C->GetCapsuleComponent()->GetCollisionObjectType(), FCollisionShape::MakeSphere(R), Q, RP) && !H.bStartPenetrating && Move->IsWalkable(H);
}

float UCatBodyClearanceComponent::Reach(const FCatBodySphere& S, const FVector& Dir, FHitResult& OutHit) const
{
	const float Len = FVector::Dist(S.Start, S.End);
	if (Len < 0.5f)
	{
		return 0.f;
	}
	const ACatCharacter* C = Cat();
	const UCharacterMovementComponent* Move = C->GetCharacterMovement();
	const UCapsuleComponent* Cap = C->GetCapsuleComponent();
	UWorld* W = GetWorld();
	const FCollisionShape Shape = FCollisionShape::MakeSphere(S.Radius);
	const float BottomZ = Cap->GetComponentLocation().Z - Cap->GetScaledCapsuleHalfHeight();
	auto CatShare = [](const AActor* A)
	{
		// two cats that both move out of each other's way each take half
		const ACatCharacter* Other = Cast<ACatCharacter>(A);
		return Other && Other->BodyClearance && Other->BodyClearance->IsResolving() ? 0.5f : 1.f;
	};

	// the world, as the capsule sees it
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatBodyReach), false, C);
	FCollisionResponseParams R;
	WorldQuery(Q, R);
	FHitResult Hit;
	bool bHit = W->SweepSingleByChannel(Hit, S.Start, S.End, FQuat::Identity, Cap->GetCollisionObjectType(), Shape, Q, R) && !Hit.bStartPenetrating;
	float Share = 1.f;
	if (bHit)
	{
		if (Cast<ACatCharacter>(Hit.GetActor()))
		{
			Share = CatShare(Hit.GetActor());
		}
		else if (Move->IsWalkable(Hit) || !IsTallObstacle(Hit, Dir, S.Start, BottomZ))
		{
			bHit = false; // a floor, ramp or step: the capsule climbs it
		}
	}
	// the other cats' heads and rumps
	FCollisionQueryParams QB(SCENE_QUERY_STAT(CatBodyReachCats), false, C);
	FHitResult BodyHit;
	if (W->SweepSingleByChannel(BodyHit, S.Start, S.End, FQuat::Identity, CatCollision::BodyProbe, Shape, QB) && !BodyHit.bStartPenetrating
		&& (!bHit || BodyHit.Time < Hit.Time))
	{
		Hit = BodyHit;
		bHit = true;
		Share = CatShare(BodyHit.GetActor());
	}
	if (!bHit)
	{
		return 0.f;
	}
	const float Deficit = Len * (1.f - Hit.Time) * Share;
	if (Deficit < CatBody::MinPush)
	{
		return 0.f;
	}
	OutHit = Hit;
	return Deficit;
}

float UCatBodyClearanceComponent::Headroom(FHitResult& OutHit) const
{
	const ACatCharacter* C = Cat();
	const UCapsuleComponent* Cap = C->GetCapsuleComponent();
	const float Half = Cap->GetScaledCapsuleHalfHeight();
	const float R = FMath::Min(HeadRadius, Half);
	const float Top = FMath::Min(EarTop, 2.f * Half + CatBody::EarMarginMax);
	const float Len = Top - Half - R;
	if (Len < 0.5f)
	{
		return 0.f;
	}
	const FVector Start = Cap->GetComponentLocation();
	const FVector End = Start + FVector(0.f, 0.f, Len);
	const FCollisionShape Shape = FCollisionShape::MakeSphere(R);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatBodyHeadroom), false, C);
	FCollisionResponseParams RP;
	WorldQuery(Q, RP);
	FHitResult Hit;
	bool bHit = GetWorld()->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, Cap->GetCollisionObjectType(), Shape, Q, RP) && !Hit.bStartPenetrating;
	FCollisionQueryParams QB(SCENE_QUERY_STAT(CatBodyHeadroomCats), false, C);
	FHitResult BodyHit;
	if (GetWorld()->SweepSingleByChannel(BodyHit, Start, End, FQuat::Identity, CatCollision::BodyProbe, Shape, QB) && !BodyHit.bStartPenetrating
		&& (!bHit || BodyHit.Time < Hit.Time))
	{
		Hit = BodyHit;
		bHit = true;
	}
	if (!bHit)
	{
		return 0.f;
	}
	const float Deficit = Len * (1.f - Hit.Time);
	if (Deficit < CatBody::MinPush)
	{
		return 0.f;
	}
	OutHit = Hit;
	return Deficit;
}

void UCatBodyClearanceComponent::TurnClear(float Dt, const FVector& Fwd)
{
	ACatCharacter* C = Cat();
	const float Yaw = (float)Fwd.Rotation().Yaw;
	// nearest clear facing, either way round, in 15 degree steps
	for (int32 Step = 1; Step <= 8; ++Step)
	{
		for (const float Sign : { 1.f, -1.f })
		{
			const float Try = Yaw + Sign * 15.f * (float)Step;
			const FVector F = FRotator(0.f, Try, 0.f).Vector();
			FCatBodySphere Head, Rump;
			GetBodySpheresFacing(F, Head, Rump);
			FHitResult H;
			if (Reach(Head, F, H) <= 0.f && Reach(Rump, -F, H) <= 0.f)
			{
				const float NewYaw = FMath::FixedTurn(Yaw, Try, CatBody::TurnRate * Dt);
				C->SetActorRotation(FRotator(0.f, NewYaw, 0.f));
				++NumTurns;
				return;
			}
		}
	}
}

void UCatBodyClearanceComponent::GrowStandRadius()
{
	ACatCharacter* C = Cat();
	UCharacterMovementComponent* Move = C->GetCharacterMovement();
	UCapsuleComponent* Cap = C->GetCapsuleComponent();
	if (C->bIsCrouched || Move->bWantsToCrouch || Cap->GetUnscaledCapsuleRadius() >= ACatCharacter::StandRadius - KINDA_SMALL_NUMBER)
	{
		return;
	}
	UWorld* W = GetWorld();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatStandRoom), false, C);
	FCollisionResponseParams R;
	Cap->InitSweepCollisionParams(Q, R);
	const ECollisionChannel Channel = Cap->GetCollisionObjectType();
	const FCollisionShape Wide = FCollisionShape::MakeCapsule(ACatCharacter::StandRadius, Cap->GetScaledCapsuleHalfHeight());
	const FVector Loc = Cap->GetComponentLocation();
	if (!W->OverlapBlockingTestByChannel(Loc, FQuat::Identity, Channel, Wide, Q, R))
	{
		Cap->SetCapsuleRadius(ACatCharacter::StandRadius, true);
		return;
	}
	// No room where it stands (it got up beside a pane or a wall): step clear by the radius difference, swept with the
	// narrow capsule so the step cannot pass through anything; otherwise stay narrow and try again next frame.
	const float Need = ACatCharacter::StandRadius - Cap->GetUnscaledCapsuleRadius() + 0.5f;
	for (int32 I = 0; I < 8; ++I)
	{
		const FVector Off = FRotator(0.f, C->GetActorRotation().Yaw + 180.f + 45.f * (float)I, 0.f).Vector() * Need;
		if (W->OverlapBlockingTestByChannel(Loc + Off, FQuat::Identity, Channel, Wide, Q, R))
		{
			continue;
		}
		FHitResult Hit;
		Move->SafeMoveUpdatedComponent(Off, Cap->GetComponentQuat(), true, Hit);
		if (!Hit.bBlockingHit)
		{
			Cap->SetCapsuleRadius(ACatCharacter::StandRadius, true);
		}
		return;
	}
}

void UCatBodyClearanceComponent::PlaceBodyShapes()
{
	ACatCharacter* C = Cat();
	if (!C || !C->HeadBody || !C->RumpBody)
	{
		return;
	}
	FCatBodySphere Head, Rump;
	GetBodySpheres(Head, Rump);
	const ECollisionEnabled::Type Want = CatCollision::FixesEnabled() ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision;
	auto Place = [Want](USphereComponent* S, const FCatBodySphere& B)
	{
		if (!FMath::IsNearlyEqual(S->GetUnscaledSphereRadius(), B.Radius, 0.01f))
		{
			S->SetSphereRadius(B.Radius, false);
		}
		S->SetWorldLocation(B.End);
		if (S->GetCollisionEnabled() != Want)
		{
			S->SetCollisionEnabled(Want);
		}
	};
	Place(C->HeadBody, Head);
	Place(C->RumpBody, Rump);
}

void UCatBodyClearanceComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(Dt, TickType, ThisTickFunction);
	ACatCharacter* C = Cat();
	UCharacterMovementComponent* Move = C ? C->GetCharacterMovement() : nullptr;
	if (!Move || !Move->UpdatedComponent)
	{
		return;
	}
	const bool bFixes = CatCollision::FixesEnabled();
	if (bFixes)
	{
		GrowStandRadius();
	}
	else if (!C->bIsCrouched && !Move->bWantsToCrouch && C->GetCapsuleComponent()->GetUnscaledCapsuleRadius() < ACatCharacter::StandRadius)
	{
		C->GetCapsuleComponent()->SetCapsuleRadius(ACatCharacter::StandRadius, true); // the old unchecked stand-up
	}
	bResolving = bFixes && ShouldResolve();
	if (bResolving)
	{
		const UCapsuleComponent* Cap = C->GetCapsuleComponent();
		const float Half = Cap->GetScaledCapsuleHalfHeight();
		const FVector Centre = Cap->GetComponentLocation();
		const FVector Fwd = C->GetActorForwardVector().GetSafeNormal2D();
		const bool bAir = Move->IsFalling();
		FCatBodySphere Head, Rump;
		GetBodySpheres(Head, Rump);
		FHitResult HeadHit, RumpHit, TopHit;
		float HeadDef = Reach(Head, Fwd, HeadHit);
		float RumpDef = Reach(Rump, -Fwd, RumpHit);
		// In the air, a wall ahead may be the back of the perch the cat is about to land on (a window sill): leave the
		// landing alone and sort the body out once it stands.
		if (bAir && (HeadDef > 0.f || RumpDef > 0.f) && HasFloorUnder(Centre, Half + CatBody::LandingWindow))
		{
			HeadDef = RumpDef = 0.f;
		}
		FVector Push = Fwd * (RumpDef - HeadDef);
		if (!bAir && !Push.IsNearlyZero(CatBody::MinPush))
		{
			// never shove a standing cat off a ledge: keep the largest part of the push that still has floor under it
			float Keep = 1.f;
			while (Keep > 0.2f && !HasFloorUnder(Centre + Push * Keep, Half + Move->MaxStepHeight))
			{
				Keep *= 0.5f;
			}
			if (Keep > 0.2f)
			{
				Push *= Keep;
			}
			else
			{
				Push = FVector::ZeroVector;
				++NumLedgeHolds;
				TurnClear(Dt, Fwd);
			}
		}
		const float TopDef = bAir ? Headroom(TopHit) : 0.f;
		Push.Z -= TopDef;
		if (!Push.IsNearlyZero(CatBody::MinPush))
		{
			const FQuat Rot = Move->UpdatedComponent->GetComponentQuat();
			FHitResult Blocked;
			Move->SafeMoveUpdatedComponent(Push, Rot, true, Blocked);
			if (Blocked.IsValidBlockingHit() && Blocked.Time < 1.f)
			{
				// slide the rest along whatever stopped it
				const FVector Rest = FVector::VectorPlaneProject(Push * (1.f - Blocked.Time), Blocked.Normal);
				if (!Rest.IsNearlyZero(CatBody::MinPush))
				{
					FHitResult Blocked2;
					Move->SafeMoveUpdatedComponent(Rest, Rot, true, Blocked2);
				}
			}
			++NumPushes;
			MaxPushCm = FMath::Max(MaxPushCm, (float)Push.Size());
		}
		// stop driving into what the body touches, or the capsule-only movement presses the nose straight back in
		auto ClipInto = [Move](const FHitResult& H, float Deficit)
		{
			const FVector N = H.ImpactNormal.GetSafeNormal2D();
			if (Deficit <= 0.f || N.IsNearlyZero())
			{
				return;
			}
			const float Into = -FVector::DotProduct(Move->Velocity, N);
			if (Into > 0.f)
			{
				Move->Velocity += N * Into;
			}
		};
		ClipInto(HeadHit, HeadDef);
		ClipInto(RumpHit, RumpDef);
		if (TopDef > 0.f && Move->Velocity.Z > 0.f)
		{
			Move->Velocity.Z = 0.f;
		}
	}
	PlaceBodyShapes();
}
