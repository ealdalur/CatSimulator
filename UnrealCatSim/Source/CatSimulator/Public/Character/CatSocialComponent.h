// Social interactions (E): sniff, head-bonk, cuddle with purring, zoomies tag.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CatSocialComponent.generated.h"

class ACatCharacter;

UENUM(BlueprintType)
enum class ECatSocialAct : uint8
{
	None,
	Sniff,
	HeadBonk,
	Cuddle,
	Tag,
	Meow
};

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatSocialComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UCatSocialComponent();

	UPROPERTY(EditAnywhere, Category = "Social") float InteractRange = 120.f;
	UPROPERTY(EditAnywhere, Category = "Social") float ComboWindow = 8.f;
	UPROPERTY(EditAnywhere, Category = "Social") float TagSpeedThreshold = 330.f;

	/** Player E: picks the best partner and escalates sniff -> bonk -> cuddle (or tag at speed). */
	bool TryInteract();
	/** AI / scripted: start a specific act with a partner. */
	bool StartAct(ACatCharacter* Partner, ECatSocialAct Act, bool bAsInitiator = true);
	void CancelSocial();

	bool IsBusy() const { return Act != ECatSocialAct::None; }
	bool IsCuddling() const { return Act == ECatSocialAct::Cuddle; }
	ECatSocialAct GetAct() const { return Act; }
	ACatCharacter* GetPartner() const { return Partner.Get(); }
	/** Seconds since the last interaction with this partner (big if never). */
	float GetAffinity(const ACatCharacter* Other) const;
	ECatSocialAct GetLastAct() const { return LastAct; }

	int32 NumInteractions = 0;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	ACatCharacter* Cat() const;
	ACatCharacter* FindPartner() const;
	bool PartnerAccepts(ACatCharacter* P) const;
	void Finish();

	ECatSocialAct Act = ECatSocialAct::None;
	ECatSocialAct LastAct = ECatSocialAct::None;
	TWeakObjectPtr<ACatCharacter> Partner;
	TWeakObjectPtr<ACatCharacter> LastPartner;
	int32 ComboStep = 0;
	double LastActTime = -100.0;
	float ActTime = 0.f;
	float ActDuration = 0.f;
	bool bInitiator = false;
	FVector CuddleSlot = FVector::ZeroVector;
	FVector CuddleStart = FVector::ZeroVector;
	TMap<TWeakObjectPtr<ACatCharacter>, double> LastContact;
};
