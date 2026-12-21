// Dance Easter eggs: swipe the studio guitar, the TV / SNES, the MasterBath speaker or Jonah's PS5 to start
// a procedural groove; the swiping cat (and nearby housemates) bust out the matching dance.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CatTypes.h"
#include "EasterEggTrigger.generated.h"

class UBoxComponent;
class UCatMusicSynthComponent;
class UPointLightComponent;

UCLASS()
class CATSIMULATOR_API AEasterEggTrigger : public AActor, public ICatInteractable
{
	GENERATED_BODY()
public:
	AEasterEggTrigger();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Egg") TObjectPtr<UBoxComponent> Box;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Egg") TObjectPtr<UCatMusicSynthComponent> Music;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Egg") TObjectPtr<UPointLightComponent> Glow;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Egg") FName EggId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Egg") ECatGroove Groove = ECatGroove::Studio;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Egg") ECatClip DanceClip = ECatClip::Dance_01_Bipedal_Groove;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Egg") FLinearColor GlowColor = FLinearColor(0.4f, 0.6f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Egg") float SessionLength = 40.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Egg") float JoinRadius = 650.f;

	/** Configure from the manifest (groove name: Studio / TV / Breakbeat). */
	UFUNCTION(BlueprintCallable, Category = "Egg") void ConfigureEgg(FName InId, const FString& GrooveName, const FString& DanceName, FVector BoxMin, FVector BoxMax);

	UFUNCTION(BlueprintCallable, Category = "Egg") void Activate(ACatCharacter* Swiper);
	UFUNCTION(BlueprintCallable, Category = "Egg") void Deactivate();
	UFUNCTION(BlueprintPure, Category = "Egg") bool IsActive() const { return bActive; }

	virtual int32 GetSwipePriority() const override { return 2; }
	virtual bool HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection) override;

	virtual void Tick(float DeltaSeconds) override;
	int32 NumActivations = 0;

protected:
	virtual void BeginPlay() override;

private:
	bool bActive = false;
	float ActiveTime = 0.f;
	TArray<TWeakObjectPtr<ACatCharacter>> Dancers;
};
