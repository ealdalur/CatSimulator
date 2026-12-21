// Render settings. The game renders with Lumen HWRT hit lighting + MegaLights + RT translucency reflections + TSR.
// P = photo mode: the frame freezes and the path tracer accumulates 256 spp (NNE denoiser) for a Cycles-grade still.
// (A live path-tracer mode was dropped: UE 5.9 traces 1 spp per frame in real time, which denoises to a smeary image.)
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

	float GetSmoothedFps() const { return SmoothedFps; }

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
	 *  while the path tracer runs (e.g. the frosted window as a Lambertian-transmitting pane), its original under Lumen. */
	void SwapPathTracerTwins(bool bPathTracer);
	UMaterialInterface* FindPathTracerTwin(UMaterialInterface* Mat);

	TArray<FCatTwinSlot> TwinSlots;
	UPROPERTY() TMap<TObjectPtr<UMaterialInterface>, TObjectPtr<UMaterialInterface>> TwinCache;
	TWeakObjectPtr<UWorld> TwinWorld;

	ECatRenderMode Mode = ECatRenderMode::LumenHWRT;
	bool bPhotoMode = false;
	bool bWasPausedBeforePhoto = false;
	ECatRenderMode ModeBeforePhoto = ECatRenderMode::LumenHWRT;
	float SmoothedFps = 0.f;
};
