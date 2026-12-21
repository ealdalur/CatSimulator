// Diagnostic (-CatHitchProbe): after the normal loading screen, confirms a cat and scripts first-time interactions
// (prop swipes, every door type, fur tufts, impact audio at a new spot, toasts) - each once, then again - logging the
// worst frame after each against the frame times just before it. Shows what still hitches on first use.
// Run with -NoCatDemo; add -LogCmds="LogPSOHitching Verbose" to name the pipelines created at runtime.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CatHitchProbe.generated.h"

UCLASS()
class CATSIMULATOR_API UCatHitchProbe : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatHitchProbe, STATGROUP_Tickables); }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

private:
	struct FEvent
	{
		FString Name;
		TWeakObjectPtr<AActor> Target;
		TFunction<void()> Fire;
	};
	struct FWindow
	{
		float MaxFrame = 0.f, MaxGame = 0.f, MaxRender = 0.f, MaxGpu = 0.f;
		int32 Frames = 0;
		void Add(float Dt);
	};
	void BuildEvents();
	void PlaceNear(AActor* Target);

	int32 Stage = 0;   // 0 wait for loading, 1 confirmed, 2 events, 3 done
	float Time = 0.f;
	int32 Index = 0;
	int32 Phase = 0;   // per event: 0 placed (settle), 1 baseline, 2 after trigger
	FWindow Base, After;
	TArray<FEvent> Events;
};
