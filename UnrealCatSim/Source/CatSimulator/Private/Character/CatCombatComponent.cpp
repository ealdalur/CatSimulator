#include "CatCombatComponent.h"
#include "CatCharacter.h"
#include "CatAnimInstance.h"
#include "CatJumpComponent.h"
#include "CatProfileDataAsset.h"
#include "CatEventSubsystem.h"
#include "FurTuftBurst.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"

#define LOCTEXT_NAMESPACE "CatCombat"

UCatCombatComponent::UCatCombatComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

ACatCharacter* UCatCombatComponent::Cat() const
{
	return Cast<ACatCharacter>(GetOwner());
}

float UCatCombatComponent::GetSpeedScale() const
{
	switch (State)
	{
	case ECatFightState::Standoff: return 0.45f;
	case ECatFightState::Brawl: return 0.85f;
	case ECatFightState::Tussle: return 0.f;
	case ECatFightState::Knockdown: return 0.f;
	case ECatFightState::Flee: return 1.25f;
	default: return 1.f;
	}
}

void UCatCombatComponent::SetState(ECatFightState S)
{
	const bool bWasCalm = State == ECatFightState::Calm;
	State = S;
	StateTime = 0.f;
	if (bWasCalm && S != ECatFightState::Calm)
	{
		if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
		{
			// only the side that has the opponent pointer and the lower address reports, so a fight is counted once
			if (Opponent.IsValid() && (!Opponent->CombatComp->IsInFight() || GetOwner() < Opponent.Get()))
			{
				Ev->NotifyFight(Cat(), Opponent.Get(), true);
			}
		}
	}
}

void UCatCombatComponent::BeginStandoff(ACatCharacter* Other)
{
	ACatCharacter* C = Cat();
	if (!C || !Other || Other == C)
	{
		return;
	}
	Opponent = Other;
	SinceLastHit = 0.f;
	if (State == ECatFightState::Calm)
	{
		SetState(ECatFightState::Standoff);
		if (C->IsDancing())
		{
			C->StopDance();
		}
		C->FaceLocation(Other->GetActorLocation());
		C->SetPosture(ECatPosture::FightStance, ECatClip::Fight_Arch_Hiss, 0.12f);
		C->PlayVoice(ECatVoice::Hiss, 0.9f);
	}
	if (Other->CombatComp && Other->CombatComp->GetOpponent() != C)
	{
		Other->CombatComp->BeginStandoff(C);
	}
}

void UCatCombatComponent::ReceiveSwipe(ACatCharacter* From, const FVector& Direction)
{
	ACatCharacter* C = Cat();
	if (!C || !From)
	{
		return;
	}
	if (InvulnerableLeft > 0.f || State == ECatFightState::Tussle || State == ECatFightState::Knockdown)
	{
		return; // dodged / already down
	}
	if (State == ECatFightState::Calm || State == ECatFightState::Flee)
	{
		const bool bWasFleeing = State == ECatFightState::Flee;
		Opponent = From;
		// a provocation bap
		ApplyDamage(5.f, From, Direction);
		if (bWasFleeing)
		{
			return;
		}
		const float Aggression = C->Profile ? C->Profile->Aggression : 0.5f;
		if (!C->IsPlayerCat() && Aggression < 0.3f && FMath::FRand() < 0.5f)
		{
			State = ECatFightState::Brawl; // so EndFight/Flee bookkeeping is consistent
			Flee();
			return;
		}
		BeginStandoff(From);
		return;
	}
	if (State == ECatFightState::Standoff)
	{
		SetState(ECatFightState::Brawl);
		if (From->CombatComp && From->CombatComp->GetState() == ECatFightState::Standoff)
		{
			From->CombatComp->SetState(ECatFightState::Brawl);
		}
		C->ReturnToLocomotion(0.1f);
		From->ReturnToLocomotion(0.1f);
	}
	ApplyDamage(SwipeDamage * FMath::FRandRange(0.8f, 1.2f), From, Direction);
}

void UCatCombatComponent::ApplyDamage(float Amount, ACatCharacter* From, const FVector& Dir)
{
	ACatCharacter* C = Cat();
	Composure = FMath::Max(0.f, Composure - Amount);
	SinceLastHit = 0.f;
	NumHitsTaken++;
	if (From && From->CombatComp)
	{
		From->CombatComp->NumHitsLanded++;
		From->CombatComp->SinceLastHit = 0.f;
	}
	const FVector D2 = Dir.GetSafeNormal2D();
	SpawnTufts(C->GetActorLocation() + FVector(0, 0, 6.f) - D2 * 6.f, D2 + FVector(0, 0, 0.6f), FMath::RandRange(9, 15));
	if (State != ECatFightState::Tussle)
	{
		C->LaunchCharacter(D2 * 170.f + FVector(0, 0, 80.f), true, false);
		C->PlayUpperBody(ECatClip::Fight_Arch_Hiss, 1.8f);
	}
	C->PlayVoice(FMath::FRand() < 0.4f ? ECatVoice::Yowl : ECatVoice::Hiss, FMath::Clamp(Amount / 15.f, 0.4f, 1.f));

	if (Composure <= 0.f && State != ECatFightState::Calm)
	{
		SetState(ECatFightState::Knockdown);
		C->SetPosture(ECatPosture::Knockdown, ECatClip::Fight_Tumble_Knockdown, 0.06f);
		C->SetMovementLocked(true);
		InvulnerableLeft = 1.3f;
	}
	else if (State == ECatFightState::Brawl && Composure < 35.f && FMath::FRand() < 0.22f)
	{
		SetState(ECatFightState::Knockdown);
		C->SetPosture(ECatPosture::Knockdown, ECatClip::Fight_Tumble_Knockdown, 0.06f);
		C->SetMovementLocked(true);
		InvulnerableLeft = 1.0f;
	}
}

bool UCatCombatComponent::HandleJumpInput(const FVector& InputAcceleration)
{
	ACatCharacter* C = Cat();
	if (!C || State == ECatFightState::Tussle || State == ECatFightState::Knockdown)
	{
		return false;
	}
	const ACatCharacter* Opp = Opponent.Get();
	const FVector In = InputAcceleration.GetSafeNormal2D();
	if (!Opp)
	{
		return C->JumpComp->RequestJump();
	}
	if (C->bIsCrouched)
	{
		return TryPounce(); // charged crouch-pounce
	}
	const FVector ToOpp = (Opp->GetActorLocation() - C->GetActorLocation()).GetSafeNormal2D();
	if (!In.IsNearlyZero() && FVector::DotProduct(In, ToOpp) < 0.55f)
	{
		return TryDodge(In);
	}
	return TryPounce();
}

bool UCatCombatComponent::TryDodge(const FVector& Direction)
{
	ACatCharacter* C = Cat();
	if (!C || !C->JumpComp->DodgeHop(Direction))
	{
		return false;
	}
	InvulnerableLeft = 0.38f;
	return true;
}

bool UCatCombatComponent::TryPounce()
{
	ACatCharacter* C = Cat();
	ACatCharacter* Opp = Opponent.Get();
	if (!C || !Opp)
	{
		return false;
	}
	const float D = FVector::Dist2D(C->GetActorLocation(), Opp->GetActorLocation());
	if (D > 280.f)
	{
		return false;
	}
	const FVector Dir = (Opp->GetActorLocation() - C->GetActorLocation()).GetSafeNormal2D();
	if (!C->JumpComp->Pounce(Dir, FMath::Clamp(D - 6.f, 50.f, 250.f)))
	{
		return false;
	}
	if (State == ECatFightState::Standoff)
	{
		SetState(ECatFightState::Brawl);
		C->ReturnToLocomotion(0.08f);
	}
	bPounceArmed = true;
	PounceArmedLeft = 0.75f;
	C->PlayVoice(ECatVoice::Yowl, 0.7f);
	return true;
}

void UCatCombatComponent::StartTussle(ACatCharacter* Other, bool bLeader)
{
	ACatCharacter* C = Cat();
	if (!C || !Other)
	{
		return;
	}
	Opponent = Other;
	SetState(ECatFightState::Tussle);
	bTussleLeader = bLeader;
	bPounceArmed = false;
	NumTussles++;
	TussleCenter = (C->GetActorLocation() + Other->GetActorLocation()) * 0.5f;
	const FVector D = C->GetActorLocation() - TussleCenter;
	TussleAngle = FMath::Atan2(D.Y, D.X);
	TussleTuftTimer = 0.f;
	C->SetMovementLocked(true);
	C->GetCharacterMovement()->StopMovementImmediately();
	C->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	C->SetPosture(ECatPosture::FightStance, ECatClip::Fight_Arch_Hiss, 0.08f);
	C->PlayAction(ECatClip::Fight_Swipe_Combo_LR, 1.5f, 0.05f, 0.1f);
	if (bLeader)
	{
		ScatterProps(TussleCenter, 110.f, 180.f);
		C->PlayVoice(ECatVoice::Yowl, 1.f);
		if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(C))
		{
			Ev->Toast(LOCTEXT("Tussle", "TORNADO TUSSLE!"), 1.5f);
		}
	}
}

void UCatCombatComponent::UpdateTussle(float Dt)
{
	ACatCharacter* C = Cat();
	ACatCharacter* Opp = Opponent.Get();
	if (!Opp || !Opp->CombatComp)
	{
		C->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		C->SetMovementLocked(false);
		EndFight();
		return;
	}
	if (!bTussleLeader)
	{
		return; // the leader positions both cats
	}
	TussleAngle += FMath::DegreesToRadians(560.f) * Dt;
	const float R = 13.f;
	const float Bob = FMath::Abs(FMath::Sin(TussleAngle * 1.5f)) * 7.f;
	const FVector Off(FMath::Cos(TussleAngle) * R, FMath::Sin(TussleAngle) * R, 0.f);
	const float HalfA = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	const float HalfB = Opp->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	const FVector Base(TussleCenter.X, TussleCenter.Y, TussleCenter.Z);
	C->SetActorLocation(Base + Off + FVector(0, 0, Bob), true);
	Opp->SetActorLocation(Base - Off + FVector(0, 0, 7.f - Bob), true);
	C->SetActorRotation(FRotator(0.f, FMath::RadiansToDegrees(TussleAngle) + 180.f + 70.f, 0.f));
	Opp->SetActorRotation(FRotator(0.f, FMath::RadiansToDegrees(TussleAngle) + 70.f, 0.f));
	(void)HalfA; (void)HalfB;

	TussleTuftTimer -= Dt;
	if (TussleTuftTimer <= 0.f)
	{
		TussleTuftTimer = 0.11f;
		const FVector Out = FVector(FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f), 0.9f);
		SpawnTufts(Base + FVector(0, 0, 10.f), Out, 4);
		Opp->CombatComp->SpawnTufts(Base + FVector(0, 0, 10.f), -Out + FVector(0, 0, 1.8f), 4);
		if (FMath::FRand() < 0.25f)
		{
			(FMath::FRand() < 0.5f ? C : Opp)->PlayVoice(FMath::FRand() < 0.5f ? ECatVoice::Yowl : ECatVoice::Hiss, 0.8f);
		}
	}
	if (StateTime >= TussleDuration)
	{
		// resolve: the pounced cat takes more
		Composure = FMath::Max(0.f, Composure - FMath::FRandRange(10.f, 18.f));
		Opp->CombatComp->Composure = FMath::Max(0.f, Opp->CombatComp->Composure - FMath::FRandRange(20.f, 32.f));
		NumHitsLanded++;
		Opp->CombatComp->NumHitsTaken++;
		ACatCharacter* Cats[2] = { C, Opp };
		const FVector Apart = Off.GetSafeNormal2D();
		for (int32 I = 0; I < 2; ++I)
		{
			ACatCharacter* X = Cats[I];
			X->GetCharacterMovement()->SetMovementMode(MOVE_Falling);
			X->SetMovementLocked(false);
			X->ReturnToLocomotion(0.1f);
			X->LaunchCharacter((I == 0 ? Apart : -Apart) * 260.f + FVector(0, 0, 220.f), true, true);
			X->CombatComp->SetState(ECatFightState::Brawl);
			X->CombatComp->SinceLastHit = 0.f;
		}
		ScatterProps(Base, 140.f, 260.f);
		UCatCombatComponent* Loser = Composure <= Opp->CombatComp->Composure ? this : Opp->CombatComp.Get();
		ACatCharacter* LoserCat = Loser == this ? C : Opp;
		Loser->SetState(ECatFightState::Knockdown);
		LoserCat->SetPosture(ECatPosture::Knockdown, ECatClip::Fight_Tumble_Knockdown, 0.06f);
		LoserCat->SetMovementLocked(true);
		Loser->InvulnerableLeft = 1.2f;
	}
}

void UCatCombatComponent::Flee()
{
	ACatCharacter* C = Cat();
	ACatCharacter* Opp = Opponent.Get();
	if (State == ECatFightState::Calm)
	{
		return;
	}
	SetState(ECatFightState::Flee);
	C->SetMovementLocked(false);
	C->ReturnToLocomotion(0.1f);
	C->PlayVoice(ECatVoice::DefeatYowl, 1.f);
	if (Opp && Opp->CombatComp && Opp->CombatComp->GetOpponent() == C)
	{
		Opp->CombatComp->EndFight(false);
		Opp->PlayVoice(ECatVoice::Yowl, 0.7f); // victory
		if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(C))
		{
			Ev->Toast(FText::Format(LOCTEXT("Won", "{0} wins the scrap! {1} bolts."),
				FText::FromString(CatClips::CatDisplayName(Opp->CatId)), FText::FromString(CatClips::CatDisplayName(C->CatId))), 2.5f);
			Ev->NotifyFight(C, Opp, false);
		}
	}
}

void UCatCombatComponent::EndFight(bool bNotify)
{
	ACatCharacter* C = Cat();
	ACatCharacter* Opp = Opponent.Get();
	if (State == ECatFightState::Calm && !Opp)
	{
		return;
	}
	if (State == ECatFightState::Tussle && C)
	{
		C->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
	}
	State = ECatFightState::Calm;
	StateTime = 0.f;
	bPounceArmed = false;
	Opponent = nullptr;
	if (C)
	{
		C->SetMovementLocked(false);
		if (C->GetPosture() == ECatPosture::FightStance || C->GetPosture() == ECatPosture::Knockdown)
		{
			C->ReturnToLocomotion(0.25f);
		}
		C->ClearLookAt();
	}
	if (bNotify && Opp && Opp->CombatComp && Opp->CombatComp->GetOpponent() == C)
	{
		Opp->CombatComp->EndFight(false);
		if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(C))
		{
			Ev->NotifyFight(C, Opp, false);
		}
	}
}

void UCatCombatComponent::SpawnTufts(const FVector& Where, const FVector& Dir, int32 Count) const
{
	const ACatCharacter* C = Cat();
	if (C && GetWorld())
	{
		AFurTuftBurst::Spawn(GetWorld(), Where, Dir, C->GetCoatColorA(), C->GetCoatColorB(), Count);
	}
}

void UCatCombatComponent::ScatterProps(const FVector& Center, float Radius, float Strength) const
{
	TArray<FOverlapResult> Over;
	FCollisionObjectQueryParams Obj(ECC_PhysicsBody);
	GetWorld()->OverlapMultiByObjectType(Over, Center, FQuat::Identity, Obj, FCollisionShape::MakeSphere(Radius));
	for (const FOverlapResult& O : Over)
	{
		UPrimitiveComponent* P = O.GetComponent();
		if (P && P->IsSimulatingPhysics())
		{
			P->WakeRigidBody();
			P->AddRadialImpulse(Center - FVector(0, 0, 10.f), Radius, Strength, ERadialImpulseFalloff::RIF_Linear, true);
		}
	}
}

void UCatCombatComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(Dt, TickType, ThisTickFunction);
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	StateTime += Dt;
	SinceLastHit += Dt;
	InvulnerableLeft = FMath::Max(0.f, InvulnerableLeft - Dt);
	if (SinceLastHit > 2.5f && State != ECatFightState::Tussle)
	{
		Composure = FMath::Min(MaxComposure, Composure + RegenPerSecond * (State == ECatFightState::Calm ? 3.f : 1.f) * Dt);
	}
	ACatCharacter* Opp = Opponent.Get();
	if (State != ECatFightState::Calm && Opp)
	{
		C->SetLookAtTarget(Opp->GetActorLocation() + FVector(0, 0, 10.f));
	}

	switch (State)
	{
	case ECatFightState::Calm:
		return;
	case ECatFightState::Standoff:
	{
		if (!Opp || FVector::Dist2D(C->GetActorLocation(), Opp->GetActorLocation()) > 650.f || StateTime > StandoffDuration + 6.f)
		{
			EndFight();
			return;
		}
		// arch-hiss while still, circle when moving
		const bool bMoving = C->GetVelocity().Size2D() > 30.f;
		if (bMoving && C->GetPosture() == ECatPosture::FightStance)
		{
			C->ReturnToLocomotion(0.15f);
		}
		else if (!bMoving && C->GetPosture() == ECatPosture::Locomotion)
		{
			C->SetPosture(ECatPosture::FightStance, ECatClip::Fight_Arch_Hiss, 0.2f);
		}
		break;
	}
	case ECatFightState::Brawl:
	{
		if (!Opp || SinceLastHit > CalmDownAfter || FVector::Dist2D(C->GetActorLocation(), Opp->GetActorLocation()) > 900.f)
		{
			EndFight();
			return;
		}
		if (bPounceArmed)
		{
			PounceArmedLeft -= Dt;
			const float D = FVector::Dist(C->GetActorLocation(), Opp->GetActorLocation());
			if (D < 36.f && Opp->CombatComp && !Opp->CombatComp->IsInvulnerable() && Opp->CombatComp->GetState() != ECatFightState::Tussle)
			{
				bPounceArmed = false;
				Opp->CombatComp->StartTussle(C, false);
				StartTussle(Opp, true);
			}
			else if (PounceArmedLeft <= 0.f || C->GetCharacterMovement()->IsMovingOnGround() && PounceArmedLeft < 0.55f)
			{
				bPounceArmed = false;
			}
		}
		break;
	}
	case ECatFightState::Tussle:
		UpdateTussle(Dt);
		break;
	case ECatFightState::Knockdown:
	{
		C->GetCharacterMovement()->StopActiveMovement();
		if (StateTime > 1.15f)
		{
			C->SetMovementLocked(false);
			if (Composure <= 0.f)
			{
				Flee();
			}
			else
			{
				C->ReturnToLocomotion(0.2f);
				SetState(ECatFightState::Brawl);
			}
		}
		break;
	}
	case ECatFightState::Flee:
	{
		if (StateTime > 4.5f)
		{
			State = ECatFightState::Calm;
			Opponent = nullptr;
			C->ClearLookAt();
		}
		break;
	}
	}
}

#undef LOCTEXT_NAMESPACE
