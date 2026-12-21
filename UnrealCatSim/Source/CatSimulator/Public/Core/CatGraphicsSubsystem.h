// Live render-mode manager (F5): Mode 1 = real-time path tracer + NNE spatial/temporal denoiser + TSR 67 %;
// Mode 2 = Lumen HWRT hit lighting + MegaLights + RT translucency reflections + TSR. P = photo mode (256 spp).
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

class UMaterialInterface;
class UMeshComponent;

/** A mesh slot that Mode 1 switched to its path-tracer material twin (see UCatGraphicsSubsystem). */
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
	UFUNCTION(BlueprintCallable, Category = "Graphics") void ToggleMode();
	UFUNCTION(BlueprintCallable, Category = "Graphics") void SetPathTracerSPP(int32 SPP);
	UFUNCTION(BlueprintCallable, Category = "Graphics") void CyclePathTracerSPP();
	UFUNCTION(BlueprintCallable, Category = "Graphics") void SetPhotoMode(bool bEnable);
	UFUNCTION(BlueprintPure, Category = "Graphics") bool IsPhotoMode() const { return bPhotoMode; }
	UFUNCTION(BlueprintPure, Category = "Graphics") ECatRenderMode GetMode() const { return Mode; }
	UFUNCTION(BlueprintPure, Category = "Graphics") int32 GetSPP() const { return SPP; }
	FString GetModeLabel() const;

	/** Startup auto-selection (spec 2.1): run Mode 1 for Seconds; keep it if >= Threshold FPS, else Mode 2. */
	void BeginAutoSelect(float Seconds = 4.f, float ThresholdFps = 60.f);
	bool IsAutoSelecting() const { return bAutoSelecting; }
	/** Average FPS measurement helper (used by verification). */
	void BeginMeasure();
	float EndMeasure(float* OutP95Ms = nullptr);
	float GetSmoothedFps() const { return SmoothedFps; }
	float GetLastAutoSelectFps() const { return AutoFps; }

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
	/** Path-tracer material twins: a slot whose material (or MID parent) has an asset "<package>_PT" uses that twin
	 *  in Mode 1 (e.g. the frosted window as a Lambertian-transmitting pane) and gets its original back in Mode 2. */
	void SwapPathTracerTwins(bool bPathTracer);
	UMaterialInterface* FindPathTracerTwin(UMaterialInterface* Mat);

	TArray<FCatTwinSlot> TwinSlots;
	UPROPERTY() TMap<TObjectPtr<UMaterialInterface>, TObjectPtr<UMaterialInterface>> TwinCache;
	TWeakObjectPtr<UWorld> TwinWorld;

	ECatRenderMode Mode = ECatRenderMode::LumenHWRT;
	int32 SPP = 1;
	bool bPhotoMode = false;
	bool bWasPausedBeforePhoto = false;
	ECatRenderMode ModeBeforePhoto = ECatRenderMode::LumenHWRT;
	bool bAutoSelecting = false;
	float AutoTime = 0.f;
	float AutoDuration = 4.f;
	float AutoThreshold = 60.f;
	float AutoFps = 0.f;
	TArray<float> Samples;
	bool bMeasuring = false;
	float SmoothedFps = 0.f;
};
