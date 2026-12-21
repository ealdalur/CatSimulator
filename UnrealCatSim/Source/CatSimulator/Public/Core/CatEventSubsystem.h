// World-level event bus and cat registry: AI hearing, HUD notifications, tag game, fight bookkeeping.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CatTypes.h"
#include "CatEventSubsystem.generated.h"

class ACatCharacter;
class AActor;

DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnCatNoise, ACatCharacter* /*Source*/, const FVector& /*Location*/, float /*Loudness*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnCatDance, ACatCharacter* /*Cat*/, ECatClip /*Clip*/, bool /*bStarted*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnPropKnocked, AActor* /*Prop*/, ACatCharacter* /*Cat*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnCatToast, const FText& /*Message*/, float /*Duration*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnCatFight, ACatCharacter* /*A*/, ACatCharacter* /*B*/, bool /*bStarted*/);

UCLASS()
class CATSIMULATOR_API UCatEventSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	static UCatEventSubsystem* Get(const UObject* WorldContext);

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatEventSubsystem, STATGROUP_Tickables); }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

	void RegisterCat(ACatCharacter* Cat);
	void UnregisterCat(ACatCharacter* Cat);
	const TArray<TWeakObjectPtr<ACatCharacter>>& GetCats() const { return Cats; }
	ACatCharacter* FindCat(ECatId Id) const;
	ACatCharacter* GetPlayerCat() const;

	void NotifyNoise(ACatCharacter* Source, const FVector& Location, float Loudness);
	void NotifyDance(ACatCharacter* Cat, ECatClip Clip, bool bStarted);
	void NotifyPropKnocked(AActor* Prop, ACatCharacter* Cat);
	void NotifyFight(ACatCharacter* A, ACatCharacter* B, bool bStarted);
	void Toast(const FText& Message, float Duration = 2.5f);

	// tag game ("zoomies tag")
	void StartTag(ACatCharacter* It, float Duration = 30.f);
	void PassTag(ACatCharacter* NewIt);
	void EndTag();
	bool IsTagActive() const { return bTagActive; }
	ACatCharacter* GetTagIt() const { return TagIt.Get(); }
	float GetTagTimeLeft() const;
	float GetTagImmunityLeft() const;

	FOnCatNoise OnNoise;
	FOnCatDance OnDance;
	FOnPropKnocked OnPropKnocked;
	FOnCatToast OnToast;
	FOnCatFight OnFight;

	int32 NumPropsKnocked = 0;
	int32 NumFights = 0;

private:
	TArray<TWeakObjectPtr<ACatCharacter>> Cats;
	TWeakObjectPtr<ACatCharacter> TagIt;
	bool bTagActive = false;
	double TagEndTime = 0.0;
	double TagPassTime = 0.0;
};
