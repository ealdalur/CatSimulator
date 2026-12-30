// Render settings. The game renders with Lumen HWRT hit lighting + MegaLights + RT translucency reflections + TSR.
// P = photo mode: the frame freezes and the path tracer accumulates 256 spp (NNE denoiser) for a Cycles-grade still.
// (A live path-tracer mode was dropped: UE 5.9 traces 1 spp per frame in real time, which denoises to a smeary image.)
// Quality levels for gameplay (Lumen): High is the Cycles-matched look; Medium and Low trade fidelity for frame rate on
// weaker GPUs. "Auto" picks one at every launch: a discrete GPU with >= 7.5 GB of its own memory and hardware ray
// tracing always gets High; anything else is measured by the loading screen while the lighting settles.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "CatGraphicsSubsystem.generated.h"

UENUM(BlueprintType)
enum class ECatRenderMode : uint8
{
	None = 0 UMETA(Hidden),
	PathTracer = 1,
	LumenHWRT = 2
};

UENUM(BlueprintType)
enum class ECatQuality : uint8
{
	Low = 0,
	Medium = 1,
	High = 2
};

/** Result of one launch-calibration update (driven by the loading screen). */
enum class ECatCalibration : uint8
{
	Measuring,  // still timing frames at the current level
	Changed,    // switched to another level: the lighting must settle again
	Done
};

class UMaterialInterface;
class UMeshComponent;

/** A mesh slot that the path tracer switched to its material twin (see UCatGraphicsSubsystem). */
struct FCatTwinSlot
{
	TWeakObjectPtr<class UMeshComponent> Comp;
	int32 Slot = 0;
	TWeakObjectPtr<class UMaterialInterface> Original;
	TWeakObjectPtr<class UMaterialInterface> Twin;
};

UCLASS()
class CATSIMULATOR_API UCatGraphicsSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()
public:
	static UCatGraphicsSubsystem* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	UFUNCTION(BlueprintCallable, Category = "Graphics") void ApplyMode(ECatRenderMode Mode);
	UFUNCTION(BlueprintCallable, Category = "Graphics") void SetPhotoMode(bool bEnable);
	UFUNCTION(BlueprintPure, Category = "Graphics") bool IsPhotoMode() const { return bPhotoMode; }
	UFUNCTION(BlueprintPure, Category = "Graphics") ECatRenderMode GetMode() const { return Mode; }
	FString GetModeLabel() const;

	/** Frames rendered in the last second (counted, not averaged per frame, so long frames weigh in). */
	float GetFps() const { return Fps; }
	/** The longest frame of the last second, in milliseconds. */
	float GetWorstFrameMs() const { return WorstFrameMs; }

	// ---- quality levels -------------------------------------------------------------------------
	ECatQuality GetQuality() const { return Quality; }
	bool IsAutoQuality() const { return bAutoQuality; }
	/** Manual choice (bAuto = false) or back to Auto (keeps the level this launch's calibration picked). */
	void SetQualitySetting(bool bAuto, ECatQuality Manual);
	/** Pause-menu button: Auto -> High -> Medium -> Low -> Auto. */
	void CycleQualitySetting();
	/** "Graphics: Auto (Medium)" */
	FString GetQualitySettingLabel() const;
	static const TCHAR* QualityName(ECatQuality Q);
	const FString& GetHardwareSummary() const { return HardwareSummary; }
	bool QualifiesForHigh() const { return bHardwareGuaranteed; }

	/** Loading screen, at the start of the lighting settle: true if this launch measures the machine. */
	bool BeginCalibration();
	/** bClear: nothing is compiling or streaming (frames are representative). */
	ECatCalibration UpdateCalibration(float RealDeltaSeconds, bool bClear);
	bool IsCalibrating() const { return bCalibrating; }
	void AbortCalibration() { if (bCalibrating) { FinishCalibration(Quality, TEXT("measurement timed out")); } }
	FString GetCalibrationText() const;

	// FTickableGameObject
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatGraphicsSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickable() const override { return !IsTemplate(); }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual ETickableTickType GetTickableTickType() const override { return IsTemplate() ? ETickableTickType::Never : ETickableTickType::Always; }

private:
	static void SetCVar(const TCHAR* Name, const FString& Value);
	static void SetCVar(const TCHAR* Name, int32 Value) { SetCVar(Name, FString::FromInt(Value)); }
	static void SetCVar(const TCHAR* Name, float Value) { SetCVar(Name, FString::SanitizeFloat(Value)); }
	void SetPathTracingShowFlag(bool bOn) const;
	/** A CVar that only Medium / Low change: its value before the first change is kept and restored for High. */
	void SetTierCVar(const TCHAR* Name, const FString& Value);
	void SetTierCVar(const TCHAR* Name, int32 Value) { SetTierCVar(Name, FString::FromInt(Value)); }
	void SetTierCVar(const TCHAR* Name, float Value) { SetTierCVar(Name, FString::SanitizeFloat(Value)); }
	void RestoreTierCVars();
	void ApplyQualityOverrides();
	void ApplyGrassQuality() const;
	/** Re-apply the gameplay settings for the current level (no-op while the path tracer / photo mode is on). */
	void ReapplyQuality();
	void FinishCalibration(ECatQuality Q, const FString& Why);
	/** Path-tracer material twins: a slot whose material (or MID parent) has an asset "<package>_PT" uses that twin
	 *  while the path tracer runs (e.g. the frosted window as a Lambertian-transmitting pane), its original under Lumen. */
	void SwapPathTracerTwins(bool bPathTracer);
	UMaterialInterface* FindPathTracerTwin(UMaterialInterface* Mat);

	TArray<FCatTwinSlot> TwinSlots;
	UPROPERTY() TMap<TObjectPtr<UMaterialInterface>, TObjectPtr<UMaterialInterface>> TwinCache;
	TWeakObjectPtr<UWorld> TwinWorld;
	/** Strand-fur denoise post-process: on in the Lumen mode (re-applied when the level changes). */
	void UpdateFurDenoise();
	UPROPERTY() TObjectPtr<UMaterialInterface> FurDenoiseMat;
	TWeakObjectPtr<UWorld> FurDenoiseWorld;
	bool bFurDenoiseOn = false;
	bool bShellFurInWorld = false;
	double FurDenoiseNextCheck = 0.0;

	ECatRenderMode Mode = ECatRenderMode::LumenHWRT;
	bool bPhotoMode = false;
	bool bWasPausedBeforePhoto = false;
	ECatRenderMode ModeBeforePhoto = ECatRenderMode::LumenHWRT;
	// frame-rate counter: frame times of the last second
	TArray<float> RecentFrames;
	float RecentSum = 0.f;
	float Fps = 0.f;
	float WorstFrameMs = 0.f;

	ECatQuality Quality = ECatQuality::High;
	bool bAutoQuality = true;
	ECatQuality AutoQuality = ECatQuality::High;   // what Auto resolves to this launch
	bool bHardwareGuaranteed = false;               // the GPU qualifies for High without measuring
	FString HardwareSummary;
	TMap<FString, FString> TierOriginals;

	// launch calibration
	bool bCalibrating = false;
	bool bCalibrated = false;
	float CalWarm = 0.f;
	TArray<float> CalFrames;
	float CalSum = 0.f;
	bool bPassed[3] = { false, false, false };
	bool bFailed[3] = { false, false, false };
	int32 CalRuns = 0;
};
