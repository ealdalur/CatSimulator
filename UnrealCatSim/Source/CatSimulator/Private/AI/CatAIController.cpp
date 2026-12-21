#include "CatAIController.h"
#include "CatCharacter.h"
#include "CatJumpComponent.h"
#include "CatPawSwipeComponent.h"
#include "CatCombatComponent.h"
#include "CatSocialComponent.h"
#include "CatProfileDataAsset.h"
#include "CatEventSubsystem.h"
#include "CatWorldData.h"
#include "SwattableProp.h"
#include "EngineUtils.h"
#include "NavigationSystem.h"
#include "NavLinkCustomComponent.h"
#include "Navigation/PathFollowingComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/World.h"

namespace
{
	float Personality(const ACatCharacter* C, int32 Which)
	{
		const UCatProfileDataAsset* P = C ? C->Profile.Get() : nullptr;
		if (!P) return 0.5f;
		return Which == 0 ? P->Energy : (Which == 1 ? P->Aggression : P->Climber);
	}
}

ACatAIController::ACatAIController()
{
	PrimaryActorTick.bCanEverTick = true;
	bWantsPlayerState = false;
	bSetControlRotationFromPawnOrientation = true;
}

ACatCharacter* ACatAIController::Cat() const
{
	return Cast<ACatCharacter>(GetPawn());
}

FString ACatAIController::GetStateName() const
{
	return StaticEnum<ECatAIState>()->GetNameStringByValue((int64)State);
}

void ACatAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	C->SetMovementLocked(false);
	C->ReturnToLocomotion(0.2f);
	C->JumpComp->OnLanded.AddDynamic(this, &ACatAIController::HandleLanded);
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		DanceHandle = Ev->OnDance.AddUObject(this, &ACatAIController::HandleDance);
		FightHandle = Ev->OnFight.AddUObject(this, &ACatAIController::HandleFight);
		NoiseHandle = Ev->OnNoise.AddUObject(this, &ACatAIController::HandleNoise);
	}
	SetState(ECatAIState::Idle, FMath::FRandRange(0.5f, 2.f));
}

void ACatAIController::OnUnPossess()
{
	if (ACatCharacter* C = Cat())
	{
		C->JumpComp->OnLanded.RemoveDynamic(this, &ACatAIController::HandleLanded);
		C->SetSprinting(false);
		C->SetWalking(false);
	}
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->OnDance.Remove(DanceHandle);
		Ev->OnFight.Remove(FightHandle);
		Ev->OnNoise.Remove(NoiseHandle);
	}
	StopMovement();
	Super::OnUnPossess();
}

void ACatAIController::SetState(ECatAIState S, float Duration)
{
	State = S;
	StateTime = 0.f;
	StateDuration = Duration;
	ActionTimer = 0.f;
	if (ACatCharacter* C = Cat())
	{
		const bool bSprint = S == ECatAIState::Flee || S == ECatAIState::TagChase || S == ECatAIState::TagRun || S == ECatAIState::Fight;
		C->SetSprinting(bSprint);
		C->SetWalking(S == ECatAIState::SwatProp || S == ECatAIState::Follow);
	}
}

void ACatAIController::SetLeash(const FVector& Center, float Radius)
{
	LeashCenter = Center;
	LeashRadius = FMath::Max(0.f, Radius);
}

void ACatAIController::OnTeleported()
{
	StopMovement();
	ActiveLink.Reset();
	GoalCat.Reset();
	GoalProp.Reset();
	if (ACatCharacter* C = Cat())
	{
		C->ClearLookAt();
	}
	SetState(ECatAIState::Idle, FMath::FRandRange(1.f, 3.5f)); // a moment in frame before wandering off
}

bool ACatAIController::StartWander(float Radius)
{
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	FNavLocation Out;
	const FVector Origin = IsLeashed() ? LeashCenter : GetPawn()->GetActorLocation();
	if (!Nav || !Nav->GetRandomReachablePointInRadius(Origin, IsLeashed() ? LeashRadius : Radius, Out))
	{
		return false;
	}
	if (MoveToLocation(Out.Location, 30.f, true, true, false, true) == EPathFollowingRequestResult::Failed)
	{
		return false;
	}
	SetState(ECatAIState::Wander, 25.f);
	return true;
}

bool ACatAIController::GoToPerch(FName PerchId)
{
	const UCatWorldData* D = UCatWorldData::Get(this);
	const FCatPerch* P = D ? D->FindPerch(PerchId) : nullptr;
	if (!P)
	{
		return false;
	}
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	FNavLocation NL;
	FVector Goal = P->Top;
	if (Nav && Nav->ProjectPointToNavigation(P->Top, NL, FVector(FMath::Max(30.f, P->Extent.X * 0.5f), FMath::Max(30.f, P->Extent.Y * 0.5f), 40.f)))
	{
		Goal = NL.Location;
	}
	const EPathFollowingRequestResult::Type R = MoveToLocation(Goal, 25.f, true, true, false, false);
	if (R == EPathFollowingRequestResult::Failed)
	{
		return false;
	}
	GoalPerch = PerchId;
	SetState(ECatAIState::GoPerch, 45.f);
	if (R == EPathFollowingRequestResult::AlreadyAtGoal)
	{
		OnArrived(true);
	}
	return true;
}

bool ACatAIController::StartPerchTrip()
{
	const UCatWorldData* D = UCatWorldData::Get(this);
	ACatCharacter* C = Cat();
	if (!D || !C || D->GetPerches().Num() == 0)
	{
		return false;
	}
	TArray<TPair<FName, float>> Weighted;
	float Sum = 0.f;
	for (const FCatPerch& P : D->GetPerches())
	{
		const float Dist = FVector::Dist(P.Top, C->GetActorLocation());
		if (Dist > 2600.f || !InLeash(P.Top, 1.3f))
		{
			continue;
		}
		float Wt = P.Cats.Contains(C->CatId) ? 4.f : 1.f;
		if (C->Profile && C->Profile->FavoritePerches.Contains(P.Id)) Wt += 4.f;
		Wt *= 1.f + Personality(C, 2) * FMath::Clamp((P.Top.Z - C->GetActorLocation().Z) / 150.f, 0.f, 1.5f);
		Wt /= 1.f + Dist / 1200.f;
		Weighted.Add({ P.Id, Wt });
		Sum += Wt;
	}
	for (int32 Try = 0; Try < 3 && Sum > 0.f; ++Try)
	{
		float Pick = FMath::FRandRange(0.f, Sum);
		for (const TPair<FName, float>& W : Weighted)
		{
			Pick -= W.Value;
			if (Pick <= 0.f)
			{
				if (GoToPerch(W.Key))
				{
					return true;
				}
				break;
			}
		}
	}
	return false;
}

bool ACatAIController::StartSocial()
{
	ACatCharacter* C = Cat();
	UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this);
	if (!C || !Ev)
	{
		return false;
	}
	ACatCharacter* Best = nullptr;
	float BestScore = -1.f;
	for (const TWeakObjectPtr<ACatCharacter>& W : Ev->GetCats())
	{
		ACatCharacter* O = W.Get();
		if (!O || O == C || (O->CombatComp && O->CombatComp->IsInFight()))
		{
			continue;
		}
		const float Dist = FVector::Dist(O->GetActorLocation(), C->GetActorLocation());
		const float Score = (O->IsPlayerCat() ? 1.5f : 1.f) / (1.f + Dist / 600.f) + FMath::FRand() * 0.3f;
		if (Dist < 2000.f && InLeash(O->GetActorLocation(), 1.5f) && Score > BestScore)
		{
			BestScore = Score;
			Best = O;
		}
	}
	if (!Best || MoveToActor(Best, 55.f, true, true, false) == EPathFollowingRequestResult::Failed)
	{
		return false;
	}
	GoalCat = Best;
	SetState(ECatAIState::Socialize, 20.f);
	return true;
}

bool ACatAIController::StartSwatProp()
{
	ACatCharacter* C = Cat();
	if (!C)
	{
		return false;
	}
	ASwattableProp* Best = nullptr;
	float BestD = 900.f;
	for (TActorIterator<ASwattableProp> It(GetWorld()); It; ++It)
	{
		ASwattableProp* P = *It;
		if (P->WasKnockedOff())
		{
			continue;
		}
		const FVector L = P->GetActorLocation();
		const float D = FVector::Dist(L, C->GetActorLocation());
		// must be sitting on something above the floor so it can fall
		if (D < BestD && L.Z > C->GetActorLocation().Z + 25.f && L.Z < C->GetActorLocation().Z + 200.f)
		{
			BestD = D;
			Best = P;
		}
	}
	if (!Best)
	{
		return false;
	}
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	FNavLocation NL;
	if (!Nav || !Nav->ProjectPointToNavigation(Best->GetActorLocation(), NL, FVector(60.f, 60.f, 40.f)))
	{
		return false;
	}
	if (MoveToLocation(NL.Location, 30.f, true, true, false, false) == EPathFollowingRequestResult::Failed)
	{
		return false;
	}
	GoalProp = Best;
	SetState(ECatAIState::SwatProp, 30.f);
	return true;
}

bool ACatAIController::StartFollow()
{
	UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this);
	ACatCharacter* P = Ev ? Ev->GetPlayerCat() : nullptr;
	if (!P || P == Cat() || MoveToActor(P, 160.f, true, true, false) == EPathFollowingRequestResult::Failed)
	{
		return false;
	}
	GoalCat = P;
	SetState(ECatAIState::Follow, FMath::FRandRange(8.f, 16.f));
	return true;
}

void ACatAIController::ChooseActivity()
{
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	NumActivities++;
	const float Energy = Personality(C, 0);
	const float Climber = Personality(C, 2);
	struct FOpt { int32 Id; float W; };
	const FOpt Opts[] = {
		{ 0, 1.6f * (1.f - Energy) + 0.3f },  // rest
		{ 1, 1.4f * Energy + 0.3f },           // wander
		{ 2, 1.8f * Climber + 0.4f },          // perch
		{ 3, 0.7f },                           // social
		{ 4, 0.7f * Energy + 0.1f },           // swat a prop off a counter
		{ 5, 0.25f },                          // stretch
		{ 6, 0.35f + 0.3f * Energy },          // follow the player around
	};
	// leashed (demo shot): stay in frame - no prop hunts across the house, no player to follow, more wandering
	auto Weight = [this](const FOpt& O) { return !IsLeashed() ? O.W : (O.Id == 4 || O.Id == 6) ? 0.f : O.Id == 1 ? O.W * 1.4f : O.W; };
	float Sum = 0.f;
	for (const FOpt& O : Opts) Sum += Weight(O);
	float Pick = FMath::FRandRange(0.f, Sum);
	int32 Choice = 0;
	for (const FOpt& O : Opts)
	{
		Pick -= Weight(O);
		if (Pick <= 0.f) { Choice = O.Id; break; }
	}
	bool bOk = false;
	switch (Choice)
	{
	case 1: bOk = StartWander(400.f + 900.f * Energy); break;
	case 2: bOk = StartPerchTrip(); break;
	case 3: bOk = StartSocial(); break;
	case 4: bOk = StartSwatProp(); break;
	case 5:
		C->PlayAction(ECatClip::Stretch_BackArch, 1.f, 0.15f, 0.25f);
		SetState(ECatAIState::Stretch, 1.5f);
		bOk = true;
		break;
	case 6: bOk = StartFollow(); break;
	default: break;
	}
	if (!bOk)
	{
		const bool bLoaf = FMath::FRand() < 0.5f;
		C->SetPosture(bLoaf ? ECatPosture::Loaf : ECatPosture::Sit, bLoaf ? ECatClip::Idle_Loaf : ECatClip::Idle_Sit, 0.4f);
		SetState(ECatAIState::Rest, FMath::FRandRange(5.f, 12.f) * (1.5f - Energy));
	}
}

void ACatAIController::OnMoveCompleted(FAIRequestID RequestID, const FPathFollowingResult& Result)
{
	Super::OnMoveCompleted(RequestID, Result);
	OnArrived(Result.IsSuccess());
}

void ACatAIController::OnArrived(bool bSuccess)
{
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	switch (State)
	{
	case ECatAIState::Wander:
		SetState(ECatAIState::Idle, FMath::FRandRange(0.5f, 3.f));
		break;
	case ECatAIState::GoPerch:
		if (bSuccess)
		{
			NumPerchesReached++;
			const bool bLoaf = FMath::FRand() < 0.6f;
			C->SetPosture(bLoaf ? ECatPosture::Loaf : ECatPosture::Sit, ECatClip::MAX, 0.4f);
			SetState(ECatAIState::Perched, FMath::FRandRange(8.f, 25.f) * (1.4f - Personality(C, 0)));
		}
		else
		{
			SetState(ECatAIState::Idle, 1.f);
		}
		break;
	case ECatAIState::Socialize:
	{
		ACatCharacter* O = GoalCat.Get();
		if (bSuccess && O && C->SocialComp)
		{
			const float Since = C->SocialComp->GetAffinity(O);
			ECatSocialAct Act = Since > 120.f ? ECatSocialAct::Sniff : ECatSocialAct::HeadBonk;
			if (Since < 60.f && (O->GetPosture() == ECatPosture::Sit || O->GetPosture() == ECatPosture::Loaf) && FMath::FRand() < 0.6f)
			{
				Act = ECatSocialAct::Cuddle;
			}
			if (Personality(C, 0) > 0.7f && FMath::FRand() < 0.25f && !IsLeashed())
			{
				Act = ECatSocialAct::Tag; // zoomies instigator (not in the attract mode: tag races out of the shot)
			}
			C->SocialComp->StartAct(O, Act, true);
			SetState(ECatAIState::Socialize, Act == ECatSocialAct::Cuddle ? 1.0e6f : 3.f);
		}
		else
		{
			SetState(ECatAIState::Idle, 1.f);
		}
		break;
	}
	case ECatAIState::SwatProp:
	{
		ASwattableProp* P = GoalProp.Get();
		if (P && FVector::Dist2D(P->GetActorLocation(), C->GetActorLocation()) < 90.f)
		{
			C->FaceLocation(P->GetActorLocation());
			C->SetLookAtTarget(P->GetActorLocation());
			ActionTimer = 0.6f; // stare... then swat
			StateDuration = 3.f;
			StateTime = 0.f;
		}
		else
		{
			SetState(ECatAIState::Idle, 1.f);
		}
		break;
	}
	case ECatAIState::Follow:
		C->SetPosture(ECatPosture::Sit, ECatClip::Idle_Sit, 0.3f);
		break;
	default:
		break;
	}
}

bool ACatAIController::BeginLinkJump(UNavLinkCustomComponent* Link, const FVector& DestPoint)
{
	ACatCharacter* C = Cat();
	if (!C || !C->JumpComp || C->GetCharacterMovement()->IsFalling())
	{
		return false;
	}
	C->ReturnToLocomotion(0.1f);
	if (!C->JumpComp->JumpToLocation(DestPoint))
	{
		return false;
	}
	ActiveLink = Link;
	LinkTime = 0.f;
	NumLinkJumps++;
	return true;
}

void ACatAIController::HandleLanded(bool bOnPerch)
{
	if (UNavLinkCustomComponent* L = ActiveLink.Get())
	{
		ActiveLink = nullptr;
		if (UPathFollowingComponent* PF = GetPathFollowingComponent())
		{
			PF->FinishUsingCustomLink(L);
		}
	}
}

void ACatAIController::HandleDance(ACatCharacter* Source, ECatClip Clip, bool bStarted)
{
	ACatCharacter* C = Cat();
	if (!C || Source == C || !bStarted || !Source || !Source->IsPlayerCat())
	{
		return;
	}
	if (State == ECatAIState::Fight || State == ECatAIState::Flee || (C->SocialComp && C->SocialComp->IsBusy()))
	{
		return;
	}
	if (FVector::Dist(Source->GetActorLocation(), C->GetActorLocation()) > 350.f)
	{
		return;
	}
	// watch curiously for 1.5 s, then join in sync
	StopMovement();
	C->ReturnToLocomotion(0.2f);
	C->FaceLocation(Source->GetActorLocation());
	C->SetLookAtTarget(Source->GetActorLocation() + FVector(0, 0, 15.f));
	DanceLeader = Source;
	PendingDance = Clip;
	SetState(ECatAIState::Watch, 1.5f);
}

void ACatAIController::HandleFight(ACatCharacter* A, ACatCharacter* B, bool bStarted)
{
	ACatCharacter* C = Cat();
	if (!C || !bStarted || C == A || C == B || !A || !B || (C->CombatComp && C->CombatComp->IsInFight()))
	{
		return;
	}
	const FVector Mid = (A->GetActorLocation() + B->GetActorLocation()) * 0.5f;
	if (FVector::Dist(Mid, C->GetActorLocation()) > 1000.f)
	{
		return;
	}
	StopMovement();
	C->ReturnToLocomotion(0.15f);
	if (FMath::FRand() < Personality(C, 1))
	{
		// leap into a chaotic 3-cat free-for-all
		ACatCharacter* Target = FVector::Dist(A->GetActorLocation(), C->GetActorLocation()) < FVector::Dist(B->GetActorLocation(), C->GetActorLocation()) ? A : B;
		GoalCat = Target;
		SetState(ECatAIState::Fight, 12.f);
		MoveToActor(Target, 40.f, true, true, false);
		return;
	}
	// otherwise hop up somewhere nearby to watch with wide eyes
	WatchTarget = Mid;
	const UCatWorldData* D = UCatWorldData::Get(this);
	if (D)
	{
		FName Best;
		float BestD = 700.f;
		for (const FCatPerch& P : D->GetPerches())
		{
			const float Dist = FVector::Dist(P.Top, C->GetActorLocation());
			if (Dist < BestD && FVector::Dist(P.Top, Mid) > 150.f)
			{
				BestD = Dist;
				Best = P.Id;
			}
		}
		if (!Best.IsNone() && GoToPerch(Best))
		{
			C->SetLookAtTarget(Mid);
			return;
		}
	}
	C->FaceLocation(Mid);
	C->SetLookAtTarget(Mid + FVector(0, 0, 10.f));
	C->SetPosture(ECatPosture::Crouch == C->GetPosture() ? ECatPosture::Crouch : ECatPosture::Sit, ECatClip::Idle_Sit, 0.3f);
	SetState(ECatAIState::Rest, 8.f);
}

void ACatAIController::HandleNoise(ACatCharacter* Source, const FVector& Location, float Loudness)
{
	ACatCharacter* C = Cat();
	if (!C || Source == C || State != ECatAIState::Rest)
	{
		return;
	}
	if (FVector::Dist(Location, C->GetActorLocation()) < 900.f * Loudness)
	{
		C->SetLookAtTarget(Location + FVector(0, 0, 10.f)); // ears perk, head turns
	}
}

bool ACatAIController::MoveAwayFrom(const FVector& Threat, float Distance)
{
	ACatCharacter* C = Cat();
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	if (!C || !Nav)
	{
		return false;
	}
	const FVector Away = (C->GetActorLocation() - Threat).GetSafeNormal2D();
	for (int32 Try = 0; Try < 6; ++Try)
	{
		const FVector Dir = Away.RotateAngleAxis(FMath::FRandRange(-60.f, 60.f), FVector::UpVector);
		FNavLocation NL;
		if (Nav->GetRandomReachablePointInRadius(C->GetActorLocation() + Dir * Distance, Distance * 0.35f, NL) &&
			FVector::Dist(NL.Location, Threat) > FVector::Dist(C->GetActorLocation(), Threat))
		{
			if (MoveToLocation(NL.Location, 40.f, true, true, false, true) != EPathFollowingRequestResult::Failed)
			{
				return true;
			}
		}
	}
	return false;
}

void ACatAIController::TickFight(float Dt)
{
	ACatCharacter* C = Cat();
	UCatCombatComponent* F = C->CombatComp;
	ACatCharacter* Opp = F->GetOpponent();
	if (!F->IsInFight())
	{
		// joining a free-for-all: start it when we get there
		ACatCharacter* T = GoalCat.Get();
		if (State == ECatAIState::Fight && T && FVector::Dist(T->GetActorLocation(), C->GetActorLocation()) < 80.f)
		{
			F->BeginStandoff(T);
			return;
		}
		if (State == ECatAIState::Fight && (StateTime > StateDuration || !T))
		{
			SetState(ECatAIState::Idle, 1.f);
		}
		return;
	}
	if (State != ECatAIState::Fight && State != ECatAIState::Flee)
	{
		SetState(ECatAIState::Fight, 60.f);
	}
	if (!Opp)
	{
		return;
	}
	const float Aggression = Personality(C, 1);
	const FVector ToOpp = Opp->GetActorLocation() - C->GetActorLocation();
	const float Dist = ToOpp.Size2D();
	ActionTimer -= Dt;
	switch (F->GetState())
	{
	case ECatFightState::Standoff:
	{
		// sideways crab-walk around the opponent
		CircleAngle += Dt * 50.f * (FMath::Sin(StateTime * 0.7f) > 0.f ? 1.f : -1.f);
		const FVector Around = Opp->GetActorLocation() - ToOpp.GetSafeNormal2D().RotateAngleAxis(CircleAngle, FVector::UpVector) * 95.f;
		RepathTimer -= Dt;
		if (RepathTimer <= 0.f)
		{
			RepathTimer = 0.4f;
			MoveToLocation(Around, 15.f, false, true, false, false);
		}
		C->FaceLocation(Opp->GetActorLocation());
		if (F->GetStateTime() > 1.f + FMath::FRand() * 0.8f && FMath::FRand() < Aggression * Dt * 2.f)
		{
			// strike first
			if (Dist < 250.f && FMath::FRand() < 0.35f)
			{
				F->TryPounce();
			}
			else
			{
				MoveToActor(Opp, 30.f, true, true, false);
			}
		}
		break;
	}
	case ECatFightState::Brawl:
	{
		if (F->GetComposureFraction() < 0.22f && FMath::FRand() > Aggression)
		{
			F->Flee();
			SetState(ECatAIState::Flee, 6.f);
			return;
		}
		// dodge an incoming swipe
		if (Opp->SwipeComp->IsSwiping() && Dist < 70.f && FMath::FRand() < (0.6f - 0.4f * Aggression) * Dt * 10.f)
		{
			const FVector Side = FVector::CrossProduct(FVector::UpVector, ToOpp.GetSafeNormal2D()) * (FMath::RandBool() ? 1.f : -1.f);
			F->TryDodge(Side - ToOpp.GetSafeNormal2D() * 0.4f);
			return;
		}
		if (Dist > 120.f && Dist < 240.f && FMath::FRand() < Aggression * Dt * 0.8f)
		{
			F->TryPounce();
			return;
		}
		if (Dist > 42.f)
		{
			RepathTimer -= Dt;
			if (RepathTimer <= 0.f)
			{
				RepathTimer = 0.3f;
				MoveToActor(Opp, 30.f, true, true, false);
			}
		}
		else
		{
			StopMovement();
			C->FaceLocation(Opp->GetActorLocation());
			if (ActionTimer <= 0.f)
			{
				ActionTimer = FMath::FRandRange(0.35f, 0.8f) * (1.3f - Aggression);
				C->RequestSwipe();
			}
		}
		break;
	}
	case ECatFightState::Flee:
		if (State != ECatAIState::Flee)
		{
			SetState(ECatAIState::Flee, 6.f);
		}
		break;
	default:
		StopMovement();
		break;
	}
}

void ACatAIController::TickFlee(float Dt)
{
	ACatCharacter* C = Cat();
	ACatCharacter* Threat = C->CombatComp->GetOpponent();
	RepathTimer -= Dt;
	if (RepathTimer <= 0.f)
	{
		RepathTimer = 1.2f;
		MoveAwayFrom(Threat ? Threat->GetActorLocation() : C->GetActorLocation() - C->GetActorForwardVector() * 100.f, 900.f);
	}
	if (StateTime > StateDuration && !C->CombatComp->IsInFight())
	{
		SetState(ECatAIState::Idle, 1.f);
	}
}

void ACatAIController::TickTag(float Dt)
{
	ACatCharacter* C = Cat();
	UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this);
	if (!Ev || !Ev->IsTagActive())
	{
		if (State == ECatAIState::TagChase || State == ECatAIState::TagRun)
		{
			StopMovement();
			SetState(ECatAIState::Idle, 1.f);
		}
		return;
	}
	ACatCharacter* It = Ev->GetTagIt();
	RepathTimer -= Dt;
	if (It == C)
	{
		if (State != ECatAIState::TagChase)
		{
			SetState(ECatAIState::TagChase, 30.f);
			RepathTimer = 0.f;
		}
		if (RepathTimer <= 0.f && Ev->GetTagImmunityLeft() <= 0.f)
		{
			RepathTimer = 0.35f;
			ACatCharacter* Target = nullptr;
			float Best = 1e9f;
			for (const TWeakObjectPtr<ACatCharacter>& W : Ev->GetCats())
			{
				if (W.IsValid() && W.Get() != C)
				{
					const float D = FVector::Dist(W->GetActorLocation(), C->GetActorLocation());
					if (D < Best) { Best = D; Target = W.Get(); }
				}
			}
			if (Target)
			{
				MoveToActor(Target, 10.f, true, true, false);
			}
		}
	}
	else if (It && FVector::Dist(It->GetActorLocation(), C->GetActorLocation()) < 800.f)
	{
		if (State != ECatAIState::TagRun)
		{
			SetState(ECatAIState::TagRun, 30.f);
			RepathTimer = 0.f;
		}
		if (RepathTimer <= 0.f)
		{
			RepathTimer = 0.9f;
			MoveAwayFrom(It->GetActorLocation(), 700.f);
		}
	}
}

void ACatAIController::Tick(float Dt)
{
	Super::Tick(Dt);
	ACatCharacter* C = Cat();
	if (!C)
	{
		return;
	}
	StateTime += Dt;

	if (bHoldForScript && !C->CombatComp->IsInFight() && !C->IsDancing() && !ActiveLink.IsValid())
	{
		if (State != ECatAIState::Idle)
		{
			StopMovement();
			SetState(ECatAIState::Idle);
		}
		return;
	}

	if (ActiveLink.IsValid())
	{
		LinkTime += Dt;
		if (LinkTime > 3.f || (C->GetCharacterMovement()->IsMovingOnGround() && !C->JumpComp->IsJumping() && LinkTime > 0.4f))
		{
			HandleLanded(false);
		}
		return;
	}
	if (C->CombatComp->IsInFight() || State == ECatAIState::Fight)
	{
		TickFight(Dt);
		if (State == ECatAIState::Flee)
		{
			TickFlee(Dt);
		}
		return;
	}
	if (State == ECatAIState::Flee)
	{
		TickFlee(Dt);
		return;
	}
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		if (IsLeashed() && (State == ECatAIState::TagChase || State == ECatAIState::TagRun))
		{
			StopMovement();
			SetState(ECatAIState::Idle, 1.f);
		}
		else if (!IsLeashed() && (Ev->IsTagActive() || State == ECatAIState::TagChase || State == ECatAIState::TagRun))
		{
			TickTag(Dt);
			if (State == ECatAIState::TagChase || State == ECatAIState::TagRun)
			{
				return;
			}
		}
	}
	if (C->IsMovementLocked() || (C->SocialComp && C->SocialComp->IsBusy()))
	{
		// cuddling / being cuddled: wait it out
		if (State == ECatAIState::Socialize && !C->SocialComp->IsBusy() && StateTime > 1.f)
		{
			SetState(ECatAIState::Idle, 1.f);
		}
		return;
	}

	switch (State)
	{
	case ECatAIState::Watch:
		if (StateTime >= StateDuration)
		{
			ACatCharacter* L = DanceLeader.Get();
			if (L && L->IsDancing() && PendingDance != ECatClip::MAX)
			{
				C->StartDance(L->GetDanceClip(), 0.f);
				SetState(ECatAIState::Dance, 120.f);
			}
			else
			{
				C->ClearLookAt();
				SetState(ECatAIState::Idle, 1.f);
			}
		}
		break;
	case ECatAIState::Dance:
	{
		ACatCharacter* L = DanceLeader.Get();
		if (!C->IsDancing() || (L && !L->IsDancing() && StateTime > 1.f))
		{
			if (C->IsDancing()) C->StopDance();
			C->ClearLookAt();
			SetState(ECatAIState::Idle, 1.f);
		}
		break;
	}
	case ECatAIState::SwatProp:
		if (ActionTimer > 0.f)
		{
			ActionTimer -= Dt;
			if (ActionTimer <= 0.f)
			{
				C->RequestSwipe();
				ActionTimer = -1.f;
			}
		}
		if (StateTime > StateDuration)
		{
			C->ClearLookAt();
			SetState(ECatAIState::Idle, 2.f);
		}
		break;
	case ECatAIState::Follow:
		if (StateTime > StateDuration)
		{
			StopMovement();
			SetState(ECatAIState::Idle, 1.f);
		}
		break;
	case ECatAIState::Idle:
	case ECatAIState::Rest:
	case ECatAIState::Perched:
	case ECatAIState::Stretch:
		if (C->IsDancing())
		{
			SetState(ECatAIState::Dance, 120.f); // an Easter egg pulled us in
			break;
		}
		if (StateTime >= StateDuration)
		{
			C->ClearLookAt();
			ChooseActivity();
		}
		break;
	default:
		if (StateDuration > 0.f && StateTime > StateDuration)
		{
			StopMovement();
			SetState(ECatAIState::Idle, 1.f);
		}
		break;
	}
}
