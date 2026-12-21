#include "CatPawSwipeComponent.h"
#include "CatCharacter.h"
#include "CatCombatComponent.h"
#include "CatEventSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"

UCatPawSwipeComponent::UCatPawSwipeComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

ACatCharacter* UCatPawSwipeComponent::Cat() const
{
	return Cast<ACatCharacter>(GetOwner());
}

bool UCatPawSwipeComponent::RequestSwipe()
{
	ACatCharacter* C = Cat();
	if (!C || bSwinging || CooldownLeft > 0.f)
	{
		return false;
	}
	bSwinging = true;
	bResolved = false;
	SwingT = 0.f;
	CooldownLeft = Cooldown;
	bRightPaw = !bRightPaw;
	NumSwipes++;
	const bool bFight = C->CombatComp && C->CombatComp->IsInFight();
	if (bFight)
	{
		C->PlayAction(ECatClip::Fight_Swipe_Combo_LR, 1.35f, 0.04f, 0.12f);
	}
	else
	{
		const ECatClip Clip = bRightPaw ? ECatClip::Swipe_Right_Paw : ECatClip::Swipe_Left_Paw;
		if (C->GetCharacterMovement()->IsMovingOnGround() && C->GetVelocity().Size2D() > 40.f)
		{
			C->PlayUpperBody(Clip, 1.25f); // layered over locomotion
		}
		else
		{
			C->PlayAction(Clip, 1.25f, 0.04f, 0.12f);
		}
	}
	return true;
}

ESwipeTargetKind UCatPawSwipeComponent::ResolveSwipe()
{
	ACatCharacter* C = Cat();
	UWorld* W = GetWorld();
	if (!C || !W)
	{
		return ESwipeTargetKind::None;
	}
	const FVector Fwd = C->GetActorForwardVector().GetSafeNormal2D();
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Fwd);
	const float Radius = C->GetCapsuleComponent()->GetScaledCapsuleRadius();
	const FVector Start = C->GetActorLocation() + Fwd * (Radius * 0.5f) + FVector(0, 0, -2.f);
	const FVector End = Start + Fwd * SweepLength;
	const FVector SwipeDir = (Fwd + Right * (bRightPaw ? -0.55f : 0.55f) + FVector(0, 0, 0.25f)).GetSafeNormal();

	FCollisionObjectQueryParams Obj;
	Obj.AddObjectTypesToQuery(ECC_WorldStatic);
	Obj.AddObjectTypesToQuery(ECC_WorldDynamic);
	Obj.AddObjectTypesToQuery(ECC_PhysicsBody);
	Obj.AddObjectTypesToQuery(ECC_Pawn);
	Obj.AddObjectTypesToQuery(ECC_Destructible);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatSwipe), false, C);
	TArray<FHitResult> Hits;
	W->SweepMultiByObjectType(Hits, Start, End, FQuat::Identity, Obj, FCollisionShape::MakeSphere(SweepRadius), Q);
	// also gather anything already inside the swing volume
	TArray<FOverlapResult> Overlaps;
	W->OverlapMultiByObjectType(Overlaps, (Start + End) * 0.5f, FQuat::Identity, Obj, FCollisionShape::MakeSphere(SweepLength * 0.5f), Q);

	const bool bInFight = C->CombatComp && C->CombatComp->IsInFight();
	struct FCand { AActor* Actor; UPrimitiveComponent* Comp; FVector Point; float Dist; int32 Priority; };
	TArray<FCand> Cands;
	float WallDist = TNumericLimits<float>::Max();
	auto Consider = [&](AActor* A, UPrimitiveComponent* Comp, const FVector& Pt, bool bCanBeWall)
	{
		if (!A || A == C)
		{
			return;
		}
		const float D = FVector::Dist(Start, Pt);
		int32 Prio = 99;
		if (ICatInteractable* I = Cast<ICatInteractable>(A))
		{
			Prio = I->GetSwipePriority();
			// In a fight, swipes go to the other cat first; otherwise a brawl next to the TV or a door would set off
			// the easter egg / swing the door instead of landing the hit.
			if (bInFight && A->IsA<ACatCharacter>())
			{
				Prio = -1;
			}
		}
		else if (Comp && Comp->IsSimulatingPhysics())
		{
			Prio = 4;
		}
		else if (bCanBeWall && Comp && Comp->GetCollisionObjectType() == ECC_WorldStatic && Comp->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block)
		{
			WallDist = FMath::Min(WallDist, D);
			return;
		}
		else
		{
			return;
		}
		for (FCand& Existing : Cands)
		{
			if (Existing.Actor == A)
			{
				if (D < Existing.Dist) { Existing.Dist = D; Existing.Point = Pt; Existing.Comp = Comp; }
				return;
			}
		}
		Cands.Add({ A, Comp, Pt, D, Prio });
	};
	for (const FHitResult& H : Hits)
	{
		Consider(H.GetActor(), H.GetComponent(), H.bStartPenetrating ? Start : FVector(H.ImpactPoint), !H.bStartPenetrating && FMath::Abs(H.ImpactNormal.Z) < 0.5f);
	}
	for (const FOverlapResult& O : Overlaps)
	{
		if (UPrimitiveComponent* P = O.GetComponent())
		{
			FVector Closest;
			if (P->GetClosestPointOnCollision(Start, Closest) < 0.f)
			{
				Closest = P->GetComponentLocation();
			}
			// keep only things in front of the cat
			if (FVector::DotProduct((Closest - C->GetActorLocation()).GetSafeNormal2D(), Fwd) > 0.15f || FVector::Dist(Closest, Start) < 8.f)
			{
				Consider(O.GetActor(), P, Closest, false);
			}
		}
	}
	// nothing behind walls (allow touching geometry the target is mounted on)
	Cands.RemoveAll([WallDist](const FCand& X) { return (X.Priority > 2 || X.Actor->IsA<ACatCharacter>()) && X.Dist > WallDist + 6.f; });
	Cands.Sort([](const FCand& A, const FCand& B) { return A.Priority != B.Priority ? A.Priority < B.Priority : A.Dist < B.Dist; });

	ESwipeTargetKind Kind = ESwipeTargetKind::None;
	int32 NumHits = 0;
	for (int32 I = 0; I < Cands.Num(); ++I)
	{
		FCand& X = Cands[I];
		if (X.Priority >= 4)
		{
			// multi-hit everything swattable in the arc
			for (int32 J = I; J < Cands.Num() && NumHits < MaxPropHits; ++J)
			{
				FCand& P = Cands[J];
				bool bOk = false;
				if (ICatInteractable* Int = Cast<ICatInteractable>(P.Actor))
				{
					bOk = Int->HandlePawSwipe(C, P.Point, SwipeDir);
				}
				else if (P.Comp && P.Comp->IsSimulatingPhysics())
				{
					const float Mass = FMath::Max(0.05f, P.Comp->GetMass());
					P.Comp->AddImpulseAtLocation(SwipeDir * PropImpulse * FMath::Sqrt(Mass) * 1.f, P.Point);
					bOk = true;
				}
				if (bOk)
				{
					++NumHits;
					LastTarget = P.Actor;
				}
			}
			if (NumHits > 0)
			{
				Kind = ESwipeTargetKind::Props;
			}
			break;
		}
		ICatInteractable* Int = Cast<ICatInteractable>(X.Actor);
		if (Int && Int->HandlePawSwipe(C, X.Point, SwipeDir))
		{
			NumHits = 1;
			LastTarget = X.Actor;
			Kind = X.Actor->IsA<ACatCharacter>() ? ESwipeTargetKind::Cat : (X.Priority <= 1 ? ESwipeTargetKind::Door : (X.Priority == 2 ? ESwipeTargetKind::EasterEgg : ESwipeTargetKind::Cat));
			break;
		}
	}
	if (Kind != ESwipeTargetKind::None)
	{
		C->PlayVoice(ECatVoice::Bap, Kind == ESwipeTargetKind::Cat ? 0.9f : 0.6f);
	}
	LastKind = Kind;
	LastNumHits = NumHits;
	OnSwipeResolved.Broadcast(Kind, NumHits);
	return Kind;
}

void UCatPawSwipeComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(Dt, TickType, ThisTickFunction);
	CooldownLeft = FMath::Max(0.f, CooldownLeft - Dt);
	if (!bSwinging)
	{
		return;
	}
	SwingT += Dt;
	if (!bResolved && SwingT >= HitTime)
	{
		bResolved = true;
		ResolveSwipe();
	}
	if (SwingT >= Cooldown)
	{
		bSwinging = false;
	}
}
