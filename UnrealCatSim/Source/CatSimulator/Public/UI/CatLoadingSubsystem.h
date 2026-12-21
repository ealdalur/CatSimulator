// Start-up loading screen. Nothing of the game is shown until the renderer is ready:
//   1. the blocking map load shows a static loading screen through the MoviePlayer (drawn on its own thread);
//   2. after the map is in, a full-screen opaque overlay stays on top while the world renders *behind* it -
//      Unreal only compiles shaders, builds GPU pipelines and streams textures for what is actually rendered - and
//      steps through: ray-tracing warm-up (hidden path tracer), Lumen warm-up, texture streaming, lighting settle. Every step also waits for the shader /
//      asset / pipeline queues to drain, and the overlay shows the live counts ("Compiling shaders 812 / 5,904").
// Game input is blocked until the overlay has faded out. Verification runs (-CatVerify) and -NoCatLoading skip it.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "CatLoadingSubsystem.generated.h"

class APlayerController;
class SWidget;
class FCatLoadingPathTracerProbe;

UCLASS()
class CATSIMULATOR_API UCatLoadingSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()
public:
	static UCatLoadingSubsystem* Get(const UObject* WorldContext);
	/** True while the loading overlay owns the screen (game input must stay blocked). */
	static bool IsLoading(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Starts the warm-up steps once the selection stage is set up (it is what the first frame will show). Returns
	 *  false when the loading screen is disabled. */
	bool BeginWarmup(APlayerController* PC);
	bool IsActive() const { return bActive; }

	// widget bindings
	FText GetStepText() const;
	FText GetDetailText() const { return DetailText; }
	TOptional<float> GetProgress() const;
	TOptional<float> GetDetailProgress() const { return DetailFrac >= 0.f ? TOptional<float>(DetailFrac) : TOptional<float>(); }

	// FTickableGameObject
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatLoadingSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickable() const override { return !IsTemplate() && bActive; }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual ETickableTickType GetTickableTickType() const override { return IsTemplate() ? ETickableTickType::Never : ETickableTickType::Conditional; }

private:
	enum class EStep : uint8 { House, RayTracing, Lumen, Streaming, Settle, Fade, Done };

	void OnPreLoadMap(const FString& MapName);
	void OnPostLoadMap(UWorld* World);
	void ShowOverlay();
	void RemoveOverlay();
	void Enter(EStep Next);
	/** Shader / asset build / pipeline queues. Fills the detail line and returns true while anything is pending. */
	bool UpdateQueues(float DeltaSeconds);
	/** One "x / y" counter that remembers the largest backlog of the current burst. */
	struct FCounter
	{
		int32 Peak = 0;
		int32 MaxPeak = 0;      // largest backlog seen during the whole loading screen (log summary)
		float WaitSeconds = 0.f; // time this queue was the one being waited on (log summary)
		float Frac(int32 Remaining)
		{
			Peak = Remaining > 0 ? FMath::Max(Peak, Remaining) : 0;
			MaxPeak = FMath::Max(MaxPeak, Peak);
			return Peak > 0 ? float(Peak - Remaining) / float(Peak) : 1.f;
		}
	};

	bool bEnabled = false;
	bool bActive = false;
	EStep Step = EStep::House;
	float StepTime = 0.f;        // time in the current step
	float QueueWaitTime = 0.f;   // total time spent waiting on compile queues (capped)
	float LumenTime = 0.f;       // time Lumen has been rendering continuously (surface cache convergence)
	int32 PTFramesAtStep = 0;    // probe frame count when the current step began
	float StepFrac = 0.f;
	float DetailFrac = -1.f;
	FText DetailText;
	FCounter Shaders, Textures, Meshes, Pipelines, Streaming;
	uint32 CompiledAtLaunch = 0; // shaders really compiled (not cache / DDC hits) before the loading screen started
	uint32 CompiledAtBurst = 0;  // ... when the current shader-job burst began
	TWeakObjectPtr<APlayerController> Player;
	TSharedPtr<SWidget> Overlay;
	TSharedPtr<FCatLoadingPathTracerProbe, ESPMode::ThreadSafe> Probe;
	FDelegateHandle PreLoadHandle, PostLoadHandle;
};
