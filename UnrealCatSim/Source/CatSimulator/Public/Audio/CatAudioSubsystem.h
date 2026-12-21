// Pooled spatial one-shots (prop impacts, door foley) for the procedural audio system.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CatTypes.h"
#include "CatFxSynthComponents.h"
#include "CatAudioSubsystem.generated.h"

UCLASS()
class CATSIMULATOR_API UCatAudioSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()
public:
	static UCatAudioSubsystem* Get(const UObject* WorldContext);

	void PlayImpact(const FVector& Location, ECatImpactMaterial Material, float Intensity, float SizeCm);
	void PlayFoley(const FVector& Location, ECatFoley Foley, float Intensity, float Duration = 0.f);

	int32 NumImpactsPlayed = 0;
	int32 NumFoleyPlayed = 0;

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }
	/** Spawns the whole emitter pool (and the fur-tuft pool) at world start, behind the loading screen: the first
	 *  impacts / door sounds / fights of a session must not spawn actors and start synth voices mid-game. */
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

private:
	ACatAudioEmitter* Acquire(const FVector& Location, float MinGap);
	UPROPERTY(Transient) TArray<TObjectPtr<ACatAudioEmitter>> Pool;
	int32 PoolSize = 12;
};
