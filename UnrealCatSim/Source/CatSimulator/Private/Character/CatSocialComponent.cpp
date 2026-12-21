#include "CatSocialComponent.h"
#include "CatCharacter.h"
#include "CatCombatComponent.h"
#include "CatAnimInstance.h"
#include "CatEventSubsystem.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/World.h"

#define LOCTEXT_NAMESPACE "CatSocial"

UCatSocialComponent::UCatSocialComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

ACatCharacter* UCatSocialComponent::Cat() const
{
	return Cast<ACatCharacter>(GetOwner());
}

float UCatSocialComponent::GetAffinity(const ACatCharacter* Other) const
{
	for (const TPair<TWeakObjectPtr<ACatCharacter>, double>& P : LastContact)
	{
		if (P.Key.Get() == Other)
		{
			return (float)(GetWorld()->GetTimeSeconds() - P.Value);
		}
	}
	return 1.0e6f;
}

ACatCharacter* UCatSocialComponent::FindPartner() const
{
	const ACatCharacter* C = Cat();
	UCatEventSubsystem* Ev = UCatEventSubsystem::Get(C);
	if (!C || !Ev)
	{
		return nullptr;
	}
	ACatCharacter* Best = nullptr;
	float BestScore = -1.f;
	const FVector Fwd = C->GetActorForwardVector().GetSafeNormal2D();
	for (const TWeakObjectPtr<ACatCharacter>& W : Ev->GetCats())
	{
		ACatCharacter* O = W.Get();
		if (!O || O == C)
		{
			continue;
		}
		const FVector D = O->GetActorLocation() - C->GetActorLocation();
		const float Dist = D.Size();
		if (Dist > InteractRange || FMath::Abs(D.Z) > 45.f)
		{
			continue;
		}
		const float Facing = FVector::DotProduct(D.GetSafeNormal2D(), Fwd);
		const float Score = (1.f - Dist / InteractRange) + Facing * 0.6f;
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = O;
		}
	}
	return Best;
}

bool UCatSocialComponent::PartnerAccepts(ACatCharacter* P) const
{
	if (!P || (P->CombatComp && P->CombatComp->IsInFight()))
	{
		return false;
	}
	if (P->SocialComp && P->SocialComp->IsBusy() && P->SocialComp->GetPartner() != Cat())
	{
		return false;
	}
	// grumpy right after a fight with us
	if (P->CombatComp && P->CombatComp->GetComposureFraction() < 0.55f)
	{
		return false;
	}
	return true;
}

bool UCatSocialComponent::TryInteract()
{
	ACatCharacter* C = Cat();
	if (!C)
	{
		return false;
	}
	UCatEventSubsystem* Ev = UCatEventSubsystem::Get(C);
	ACatCharacter* P = FindPartner();
	if (!P)
	{
		C->PlayVoice(FMath::FRand() < 0.5f ? ECatVoice::Meow : ECatVoice::Trill, 0.8f);
		C->PlayAction(ECatClip::Sniff_Forward, 1.3f, 0.1f, 0.2f);
		LastAct = ECatSocialAct::Meow;
		return true;
	}
	// zoomies tag at speed (or tagging back during a tag game)
	if (Ev && (C->GetVelocity().Size2D() > TagSpeedThreshold || (Ev->IsTagActive() && Ev->GetTagIt() == C)))
	{
		return StartAct(P, ECatSocialAct::Tag);
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (LastPartner.Get() != P || Now - LastActTime > ComboWindow)
	{
		ComboStep = 0;
	}
	const ECatSocialAct Next = ComboStep == 0 ? ECatSocialAct::Sniff : (ComboStep == 1 ? ECatSocialAct::HeadBonk : ECatSocialAct::Cuddle);
	return StartAct(P, Next);
}

bool UCatSocialComponent::StartAct(ACatCharacter* P, ECatSocialAct NewAct, bool bAsInitiator)
{
	ACatCharacter* C = Cat();
	if (!C || !P || P == C || NewAct == ECatSocialAct::None)
	{
		return false;
	}
	if (bAsInitiator && NewAct != ECatSocialAct::Tag && !PartnerAccepts(P))
	{
		// rejection: partner hisses, we flatten
		P->FaceLocation(C->GetActorLocation());
		P->PlayVoice(ECatVoice::Hiss, 0.6f);
		P->PlayUpperBody(ECatClip::Fight_Arch_Hiss, 1.6f);
		C->PlayAction(ECatClip::Crouch_Idle, 1.f, 0.1f, 0.3f);
		ComboStep = 0;
		return false;
	}
	if (IsBusy())
	{
		Finish();
	}
	if (C->IsDancing())
	{
		C->StopDance();
	}
	Partner = P;
	LastPartner = P;
	Act = NewAct;
	LastAct = NewAct;
	bInitiator = bAsInitiator;
	ActTime = 0.f;
	LastActTime = GetWorld()->GetTimeSeconds();
	LastContact.Add(P, LastActTime);
	NumInteractions += bAsInitiator ? 1 : 0;
	if (bAsInitiator)
	{
		C->FaceLocation(P->GetActorLocation());
		C->SetLookAtTarget(P->GetActorLocation() + FVector(0, 0, 12.f));
	}
	C->GetCharacterMovement()->StopMovementImmediately();
	UCatEventSubsystem* Ev = UCatEventSubsystem::Get(C);

	switch (NewAct)
	{
	case ECatSocialAct::Sniff:
		ActDuration = FMath::Max(0.9f, C->PlayAction(ECatClip::Sniff_Forward, 1.f, 0.12f, 0.2f));
		C->PlayVoice(ECatVoice::Sniff, 0.7f);
		ComboStep = bAsInitiator ? 1 : ComboStep;
		if (bAsInitiator && P->SocialComp && !P->IsPlayerCat() && FMath::FRand() < 0.7f)
		{
			P->SocialComp->StartAct(C, ECatSocialAct::Sniff, false); // sniffs back
		}
		break;
	case ECatSocialAct::HeadBonk:
		ActDuration = FMath::Max(1.0f, C->PlayAction(ECatClip::Head_Bonk_Rub, 1.f, 0.12f, 0.25f));
		C->PlayVoice(ECatVoice::Trill, 0.7f);
		ComboStep = bAsInitiator ? 2 : ComboStep;
		if (bAsInitiator)
		{
			P->SetPurring(0.6f);
			P->FaceLocation(C->GetActorLocation());
			if (P->SocialComp && !P->IsPlayerCat())
			{
				P->SocialComp->StartAct(C, ECatSocialAct::HeadBonk, false);
			}
		}
		break;
	case ECatSocialAct::Cuddle:
	{
		ActDuration = P->IsPlayerCat() || C->IsPlayerCat() ? 1.0e6f : FMath::FRandRange(12.f, 30.f);
		C->SetMovementLocked(true);
		if (bAsInitiator)
		{
			// settle side by side, partner keeps its spot
			const FVector Side = FVector::CrossProduct(FVector::UpVector, P->GetActorForwardVector().GetSafeNormal2D());
			const float Sign = FVector::DotProduct(C->GetActorLocation() - P->GetActorLocation(), Side) >= 0.f ? 1.f : -1.f;
			CuddleStart = C->GetActorLocation();
			CuddleSlot = P->GetActorLocation() + Side * Sign * 17.f;
			CuddleSlot.Z = C->GetActorLocation().Z;
			if (P->SocialComp)
			{
				P->SocialComp->StartAct(C, ECatSocialAct::Cuddle, false);
			}
			if (Ev)
			{
				Ev->Toast(FText::Format(LOCTEXT("Cuddle", "{0} and {1} curl up together"),
					FText::FromString(CatClips::CatDisplayName(C->CatId)), FText::FromString(CatClips::CatDisplayName(P->CatId))), 2.f);
			}
		}
		else
		{
			CuddleStart = CuddleSlot = C->GetActorLocation();
		}
		C->SetPosture(ECatPosture::Cuddle, ECatClip::Cuddle_Curl_Together, 0.4f);
		C->SetPurring(0.9f);
		C->PlayVoice(ECatVoice::PurrStart, 0.6f);
		ComboStep = 0;
		break;
	}
	case ECatSocialAct::Tag:
	{
		ActDuration = 0.35f;
		C->PlayUpperBody(FMath::RandBool() ? ECatClip::Swipe_Left_Paw : ECatClip::Swipe_Right_Paw, 1.4f);
		C->PlayVoice(ECatVoice::Chirp, 0.9f);
		if (Ev)
		{
			if (!Ev->IsTagActive())
			{
				Ev->StartTag(P, 30.f);
				P->PlayVoice(ECatVoice::TagYoureIt, 0.9f);
			}
			else
			{
				Ev->PassTag(P);
			}
		}
		break;
	}
	default:
		ActDuration = 1.f;
		break;
	}
	return true;
}

void UCatSocialComponent::Finish()
{
	ACatCharacter* C = Cat();
	const ECatSocialAct Was = Act;
	Act = ECatSocialAct::None;
	ACatCharacter* P = Partner.Get();
	Partner = nullptr;
	if (!C)
	{
		return;
	}
	C->ClearLookAt();
	if (Was == ECatSocialAct::Cuddle)
	{
		C->SetMovementLocked(false);
		C->SetPurring(0.f);
		C->ReturnToLocomotion(0.35f);
		if (P && P->SocialComp && P->SocialComp->IsCuddling() && P->SocialComp->GetPartner() == C)
		{
			P->SocialComp->CancelSocial();
		}
	}
	else if (Was == ECatSocialAct::HeadBonk && P && bInitiator)
	{
		P->SetPurring(0.f);
	}
}

void UCatSocialComponent::CancelSocial()
{
	if (IsBusy())
	{
		Finish();
	}
}

void UCatSocialComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(Dt, TickType, ThisTickFunction);
	if (!IsBusy())
	{
		return;
	}
	ACatCharacter* C = Cat();
	ACatCharacter* P = Partner.Get();
	if (!C || !P || (C->CombatComp && C->CombatComp->IsInFight()))
	{
		Finish();
		return;
	}
	ActTime += Dt;
	if (Act == ECatSocialAct::Cuddle)
	{
		if (bInitiator && ActTime < 0.6f)
		{
			const float A = FMath::InterpEaseInOut(0.f, 1.f, FMath::Clamp(ActTime / 0.6f, 0.f, 1.f), 2.f);
			C->SetActorLocation(FMath::Lerp(CuddleStart, CuddleSlot, A), true);
			const FRotator Target = P->GetActorRotation();
			C->SetActorRotation(FMath::RInterpTo(C->GetActorRotation(), Target, Dt, 6.f));
		}
		if (FVector::Dist(C->GetActorLocation(), P->GetActorLocation()) > 80.f)
		{
			Finish();
			return;
		}
	}
	if (ActTime >= ActDuration)
	{
		Finish();
	}
}

#undef LOCTEXT_NAMESPACE
