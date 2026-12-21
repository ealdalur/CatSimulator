// Per-cat procedural voice: formant meows/chirps/trills/yowls, hiss, purr, paw footsteps per surface.
// Rendered by a C++ ISoundGenerator; spatialised, occluded (trace) and sent to AudioVolume reverb.
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "CatTypes.h"
#include "CatSynthComponent.generated.h"

class FCatVoiceGenerator;

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatSynthComponent : public USynthComponent
{
	GENERATED_BODY()
public:
	UCatSynthComponent(const FObjectInitializer& ObjectInitializer);

	void Configure(float PitchHz, float Brightness, float PurrDepth);
	void TriggerVoice(ECatVoice Voice, float Intensity = 1.f);
	void TriggerFootstep(ECatSurface Surface, float Intensity = 0.5f);
	void SetPurr(float Level);

	/** stats for verification */
	int32 NumVoiceEvents = 0;
	int32 NumFootsteps = 0;
	float GetPurrLevel() const { return PurrTarget; }

protected:
	virtual void BeginPlay() override;
	virtual ISoundGeneratorPtr CreateSoundGenerator(const FSoundGeneratorInitParams& InParams) override;

private:
	TSharedPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> GetGen() const;
	mutable FCriticalSection GenLock;
	TWeakPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> Gen;
	float Pitch = 480.f;
	float Bright = 0.5f;
	float Depth = 0.5f;
	float PurrTarget = 0.f;
};

/** Shared attenuation preset for all in-world procedural sources. */
namespace CatAudio
{
	CATSIMULATOR_API void ApplyWorldAttenuation(USynthComponent* Synth, float FalloffDistance, float InnerRadius);
}
