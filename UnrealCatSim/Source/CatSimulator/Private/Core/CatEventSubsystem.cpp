#include "CatEventSubsystem.h"
#include "CatCharacter.h"
#include "Engine/World.h"

#define LOCTEXT_NAMESPACE "CatEvents"

UCatEventSubsystem* UCatEventSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UCatEventSubsystem>() : nullptr;
}

void UCatEventSubsystem::Tick(float DeltaTime)
{
	if (!bTagActive)
	{
		return;
	}
	ACatCharacter* It = TagIt.Get();
	if (!It || GetWorld()->GetTimeSeconds() > TagEndTime)
	{
		EndTag();
		return;
	}
	if (GetTagImmunityLeft() > 0.f)
	{
		return;
	}
	for (const TWeakObjectPtr<ACatCharacter>& W : Cats)
	{
		ACatCharacter* O = W.Get();
		if (O && O != It && FVector::Dist(O->GetActorLocation(), It->GetActorLocation()) < 34.f)
		{
			PassTag(O);
			break;
		}
	}
}

void UCatEventSubsystem::RegisterCat(ACatCharacter* Cat)
{
	Cats.RemoveAll([](const TWeakObjectPtr<ACatCharacter>& P) { return !P.IsValid(); });
	Cats.AddUnique(Cat);
}

void UCatEventSubsystem::UnregisterCat(ACatCharacter* Cat)
{
	Cats.Remove(Cat);
}

ACatCharacter* UCatEventSubsystem::FindCat(ECatId Id) const
{
	for (const TWeakObjectPtr<ACatCharacter>& P : Cats)
	{
		if (P.IsValid() && P->CatId == Id)
		{
			return P.Get();
		}
	}
	return nullptr;
}

ACatCharacter* UCatEventSubsystem::GetPlayerCat() const
{
	for (const TWeakObjectPtr<ACatCharacter>& P : Cats)
	{
		if (P.IsValid() && P->IsPlayerCat())
		{
			return P.Get();
		}
	}
	return nullptr;
}

void UCatEventSubsystem::NotifyNoise(ACatCharacter* Source, const FVector& Location, float Loudness)
{
	OnNoise.Broadcast(Source, Location, Loudness);
}

void UCatEventSubsystem::NotifyDance(ACatCharacter* Cat, ECatClip Clip, bool bStarted)
{
	OnDance.Broadcast(Cat, Clip, bStarted);
}

void UCatEventSubsystem::NotifyPropKnocked(AActor* Prop, ACatCharacter* Cat)
{
	++NumPropsKnocked;
	OnPropKnocked.Broadcast(Prop, Cat);
}

void UCatEventSubsystem::NotifyFight(ACatCharacter* A, ACatCharacter* B, bool bStarted)
{
	NumFights += bStarted ? 1 : 0;
	OnFight.Broadcast(A, B, bStarted);
}

void UCatEventSubsystem::Toast(const FText& Message, float Duration)
{
	UE_LOG(LogCatSim, Log, TEXT("[toast] %s"), *Message.ToString());
	OnToast.Broadcast(Message, Duration);
}

void UCatEventSubsystem::StartTag(ACatCharacter* It, float Duration)
{
	bTagActive = true;
	TagIt = It;
	TagEndTime = GetWorld()->GetTimeSeconds() + Duration;
	TagPassTime = GetWorld()->GetTimeSeconds();
	if (It)
	{
		Toast(FText::Format(LOCTEXT("TagStart", "Zoomies tag! {0} is it!"), FText::FromString(CatClips::CatDisplayName(It->CatId))));
	}
}

void UCatEventSubsystem::PassTag(ACatCharacter* NewIt)
{
	if (!bTagActive || !NewIt || NewIt == TagIt.Get() || GetTagImmunityLeft() > 0.f)
	{
		return;
	}
	TagIt = NewIt;
	TagPassTime = GetWorld()->GetTimeSeconds();
	TagEndTime = FMath::Max(TagEndTime, TagPassTime + 10.0);
	NewIt->PlayVoice(ECatVoice::TagYoureIt, 0.8f);
	Toast(FText::Format(LOCTEXT("TagPass", "Tag! {0} is it!"), FText::FromString(CatClips::CatDisplayName(NewIt->CatId))), 1.8f);
}

void UCatEventSubsystem::EndTag()
{
	if (bTagActive)
	{
		bTagActive = false;
		TagIt = nullptr;
		Toast(LOCTEXT("TagEnd", "Zoomies over."), 1.8f);
	}
}

float UCatEventSubsystem::GetTagTimeLeft() const
{
	return bTagActive ? (float)FMath::Max(0.0, TagEndTime - GetWorld()->GetTimeSeconds()) : 0.f;
}

float UCatEventSubsystem::GetTagImmunityLeft() const
{
	return bTagActive ? (float)FMath::Max(0.0, TagPassTime + 1.5 - GetWorld()->GetTimeSeconds()) : 0.f;
}

#undef LOCTEXT_NAMESPACE
