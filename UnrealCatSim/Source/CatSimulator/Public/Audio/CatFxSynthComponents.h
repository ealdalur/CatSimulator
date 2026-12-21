// Procedural impact (modal synthesis), door/machine foley and music step-sequencer synths.
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "GameFramework/Actor.h"
#include "CatTypes.h"
#include "CatFxSynthComponents.generated.h"

class FCatImpactGenerator;
class FCatMusicGenerator;

UENUM(BlueprintType)
enum class ECatFoley : uint8
{
	DoorCreak,
	DoorLatch,
	DoorThud,
	SlideRumble,
	GarageMotor,
	MachineHum,
	Ding,
	Splash,
	Rattle
};

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatImpactSynthComponent : public USynthComponent
{
	GENERATED_BODY()
public:
	UCatImpactSynthComponent(const FObjectInitializer& ObjectInitializer);
	void TriggerImpact(ECatImpactMaterial Material, float Intensity, float SizeCm);
	void TriggerFoley(ECatFoley Foley, float Intensity, float Duration = 0.f);
	/** Continuous loop level for MachineHum (Roborock). */
	void SetHum(float Level, float PitchScale = 1.f);
	int32 NumTriggers = 0;

protected:
	virtual void BeginPlay() override;
	virtual ISoundGeneratorPtr CreateSoundGenerator(const FSoundGeneratorInitParams& InParams) override;

private:
	TSharedPtr<FCatImpactGenerator, ESPMode::ThreadSafe> GetGen() const;
	mutable FCriticalSection GenLock;
	TWeakPtr<FCatImpactGenerator, ESPMode::ThreadSafe> Gen;
};

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatMusicSynthComponent : public USynthComponent
{
	GENERATED_BODY()
public:
	UCatMusicSynthComponent(const FObjectInitializer& ObjectInitializer);
	void SetGroove(ECatGroove Groove, float Volume = 0.8f);
	ECatGroove GetGroove() const { return Groove; }
	/** Use for 2D UI music (selection screen). */
	void MakeNonSpatial();

protected:
	virtual void BeginPlay() override;
	virtual ISoundGeneratorPtr CreateSoundGenerator(const FSoundGeneratorInitParams& InParams) override;

private:
	TSharedPtr<FCatMusicGenerator, ESPMode::ThreadSafe> GetGen() const;
	mutable FCriticalSection GenLock;
	TWeakPtr<FCatMusicGenerator, ESPMode::ThreadSafe> Gen;
	ECatGroove Groove = ECatGroove::None;
	float Volume = 0.8f;
};

/** Pooled emitter actor used by UCatAudioSubsystem. */
UCLASS(NotPlaceable)
class CATSIMULATOR_API ACatAudioEmitter : public AActor
{
	GENERATED_BODY()
public:
	ACatAudioEmitter();
	UPROPERTY(VisibleAnywhere) TObjectPtr<UCatImpactSynthComponent> Synth;
	double LastUse = -1.0;
};
