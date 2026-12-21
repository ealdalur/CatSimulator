#include "CatGraphicsSubsystem.h"
#include "CatTypes.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Components/MeshComponent.h"
#include "Engine/GameInstance.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"
#include "Misc/Parse.h"
#include "ShowFlags.h"

UCatGraphicsSubsystem* UCatGraphicsSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UCatGraphicsSubsystem>() : nullptr;
}

void UCatGraphicsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	int32 SppArg = 0;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatSPP="), SppArg))
	{
		SPP = FMath::Clamp(SppArg, 1, 4);
	}
}

void UCatGraphicsSubsystem::Deinitialize()
{
	Super::Deinitialize();
}

void UCatGraphicsSubsystem::SetCVar(const TCHAR* Name, const FString& Value)
{
	if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		V->Set(*Value, ECVF_SetByCode);
	}
	else
	{
		UE_LOG(LogCatSim, Verbose, TEXT("CVar %s not present in this build"), Name);
	}
}

void UCatGraphicsSubsystem::SetPathTracingShowFlag(bool bOn) const
{
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->EngineShowFlags.SetPathTracing(bOn);
	}
}

void UCatGraphicsSubsystem::ApplyMode(ECatRenderMode NewMode)
{
	Mode = NewMode;
	if (Mode == ECatRenderMode::PathTracer)
	{
		// MODE 1 - continuous real-time low-spp path tracing + NNE neural spatial+temporal denoising
		SetCVar(TEXT("r.PathTracing.SamplesPerPixel"), bPhotoMode ? 256 : SPP);
		SetCVar(TEXT("r.PathTracing.ProgressDisplay"), 0);
		SetCVar(TEXT("r.PathTracing.Denoiser"), 1);
		SetCVar(TEXT("r.PathTracing.SpatialDenoiser"), 1);
		SetCVar(TEXT("r.PathTracing.Denoiser.Name"), FString(TEXT("NNEDenoiser")));
		SetCVar(TEXT("r.PathTracing.TemporalDenoiser"), bPhotoMode ? 0 : 1);
		SetCVar(TEXT("r.PathTracing.TemporalDenoiser.Name"), FString(TEXT("NNEDenoiser")));
		SetCVar(TEXT("r.PathTracing.MaxBounces"), 16); // Cycles scene: max_bounces 16 (diffuse 10)
		// Clamp is relative to exposure; Cycles clamps indirect at 30 absolute = 36*2^ev pre-exposed
		// (33 outdoors .. ~1400 deep interiors). 512 keeps sun-bounce GI in rooms without outdoor fireflies.
		SetCVar(TEXT("r.PathTracing.MaxPathIntensity"), 512.f);
		SetCVar(TEXT("r.PathTracing.ApproximateCaustics"), 1);
		SetCVar(TEXT("r.PathTracing.MISMode"), 2);
		SetCVar(TEXT("r.AntiAliasingMethod"), 4);
		SetCVar(TEXT("r.ScreenPercentage"), bPhotoMode ? 100 : 67);
		SetPathTracingShowFlag(true);
	}
	else
	{
		// MODE 2 - Lumen HWRT with hit lighting for GI + reflections (5.9: LightingMode 1), MegaLights, RT translucency
		SetPathTracingShowFlag(false);
		SetCVar(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		SetCVar(TEXT("r.ReflectionMethod"), 1);
		SetCVar(TEXT("r.Lumen.HardwareRayTracing"), 1);
		SetCVar(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 1);
		SetCVar(TEXT("r.Lumen.Reflections.MaxBounces"), 2);
		SetCVar(TEXT("r.Lumen.TranslucencyReflections.FrontLayer.Enable"), 1);
		// Lumen ray-traced translucency: every translucent layer is traced with hit lighting. With the raster path only
		// the front-most layer gets Lumen reflections; the others (back faces of the blend's closed glass slabs, globes,
		// bottles, toy-box windows) read the translucency radiance cache and, where it has no probe, "unshadowed
		// skylight" (ForwardLightingCommon.ush) - 6-9 EV over an interior's exposure, i.e. glowing glass everywhere.
		SetCVar(TEXT("r.RayTracedTranslucency.Allowed"), 1);
		// Shadow rays from hit-lit points pass translucent geometry with fractional visibility (default: masked only).
		SetCVar(TEXT("r.Lumen.HardwareRayTracing.HitLighting.ShadowTranslucencyMode"), 2);
		// Every pane in the blend is a closed slab (2 faces): a view through two windows is 4 events, so the default
		// budgets (4 primary / 2 secondary) end such paths early.
		// NB ray-traced translucency also makes Lumen's opaque GI / reflection rays stop skipping translucent sections
		// (LumenHardwareRayTracingMaterials.cpp: SkipTranslucent = 0), and instance masks are per mesh - so glass must
		// never share a mesh with opaque sections (the exporter splits them; see ue_translucent in export_to_unreal.py).
		SetCVar(TEXT("r.RayTracedTranslucency.MaxPrimaryHitEvents"), 8);
		SetCVar(TEXT("r.RayTracedTranslucency.MaxSecondaryHitEvents"), 6);
		// Reflection screen traces: a mirror's reflected rays leave the screen almost at once, and the screen trace
		// returned on-screen geometry along the way (Cam_20's side mirror showed the vanity instead of the towel rack
		// the path tracer reflects). Hit-lighting reflections (LightingMode 1) trace those rays in the scene instead.
		SetCVar(TEXT("r.Lumen.Reflections.ScreenTraces"), 0);
		// Lumen's firefly clamps are relative to pre-exposure (10/5/40/40 by default); interiors lit by
		// sun bounce sit 6-9 EV above the sky, so the defaults cut most of their GI (Cam_18: -4.4 EV vs Cycles).
		SetCVar(TEXT("r.Lumen.ScreenProbeGather.MaxRayIntensity"), 200.f);
		SetCVar(TEXT("r.Lumen.ScreenProbeGather.ShortRangeGI.MaxRayIntensity"), 200.f);
		SetCVar(TEXT("r.LumenScene.Radiosity.MaxRayIntensity"), 200.f);
		SetCVar(TEXT("r.Lumen.WorldCache.MaxRayIntensity"), 200.f);
		SetCVar(TEXT("r.MegaLights.Allowed"), 1);
		SetCVar(TEXT("r.Shadow.Virtual.Enable"), 1);
		SetCVar(TEXT("r.RayTracing.Shadows"), 1);
		SetCVar(TEXT("r.AntiAliasingMethod"), 4);
		SetCVar(TEXT("r.ScreenPercentage"), 75);
	}
	SwapPathTracerTwins(Mode == ECatRenderMode::PathTracer);
	UE_LOG(LogCatSim, Log, TEXT("Render mode -> %s"), *GetModeLabel());
}

UMaterialInterface* UCatGraphicsSubsystem::FindPathTracerTwin(UMaterialInterface* Mat)
{
	if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Mat))
	{
		Mat = MID->Parent;
	}
	if (!Mat || Mat->GetOutermost() == GetTransientPackage())
	{
		return nullptr;
	}
	if (const TObjectPtr<UMaterialInterface>* Hit = TwinCache.Find(Mat))
	{
		return *Hit;
	}
	UMaterialInterface* Twin = nullptr;
	const FString Pkg = Mat->GetOutermost()->GetName() + TEXT("_PT");
	if (FPackageName::DoesPackageExist(Pkg))
	{
		Twin = LoadObject<UMaterialInterface>(nullptr, *(Pkg + TEXT(".") + FPackageName::GetShortName(Pkg)));
	}
	TwinCache.Add(Mat, Twin);
	return Twin;
}

void UCatGraphicsSubsystem::SwapPathTracerTwins(bool bPathTracer)
{
	UWorld* W = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
	// restore whatever an earlier Mode 1 swapped (only slots still holding the twin we set)
	for (const FCatTwinSlot& S : TwinSlots)
	{
		UMeshComponent* C = S.Comp.Get();
		if (C && S.Original.IsValid() && C->GetMaterial(S.Slot) == S.Twin.Get())
		{
			C->SetMaterial(S.Slot, S.Original.Get());
		}
	}
	TwinSlots.Reset();
	if (!bPathTracer || !W)
	{
		return;
	}
	TwinWorld = W;
	for (TObjectIterator<UMeshComponent> It; It; ++It)
	{
		UMeshComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered())
		{
			continue;
		}
		for (int32 i = 0, N = C->GetNumMaterials(); i < N; ++i)
		{
			UMaterialInterface* Cur = C->GetMaterial(i);
			if (UMaterialInterface* Twin = FindPathTracerTwin(Cur))
			{
				TwinSlots.Add({ C, i, Cur, Twin });
				C->SetMaterial(i, Twin);
			}
		}
	}
	UE_LOG(LogCatSim, Log, TEXT("Path tracer material twins: %d slots"), TwinSlots.Num());
}

void UCatGraphicsSubsystem::ToggleMode()
{
	if (bPhotoMode)
	{
		SetPhotoMode(false);
	}
	ApplyMode(Mode == ECatRenderMode::PathTracer ? ECatRenderMode::LumenHWRT : ECatRenderMode::PathTracer);
}

void UCatGraphicsSubsystem::SetPathTracerSPP(int32 InSPP)
{
	SPP = InSPP <= 1 ? 1 : (InSPP <= 2 ? 2 : 4);
	if (Mode == ECatRenderMode::PathTracer && !bPhotoMode)
	{
		SetCVar(TEXT("r.PathTracing.SamplesPerPixel"), SPP);
	}
}

void UCatGraphicsSubsystem::CyclePathTracerSPP()
{
	SetPathTracerSPP(SPP == 1 ? 2 : (SPP == 2 ? 4 : 1));
}

void UCatGraphicsSubsystem::SetPhotoMode(bool bEnable)
{
	if (bEnable == bPhotoMode)
	{
		return;
	}
	UWorld* W = GetWorld();
	APlayerController* PC = W ? UGameplayStatics::GetPlayerController(W, 0) : nullptr;
	bPhotoMode = bEnable;
	if (bEnable)
	{
		bWasPausedBeforePhoto = PC && PC->IsPaused();
		ModeBeforePhoto = Mode;
		if (PC) PC->SetPause(true);
		// photo mode always uses the path tracer and accumulates 256 spp on the frozen frame
		ApplyMode(ECatRenderMode::PathTracer);
	}
	else
	{
		if (PC && !bWasPausedBeforePhoto) PC->SetPause(false);
		ApplyMode(ModeBeforePhoto);
	}
}

FString UCatGraphicsSubsystem::GetModeLabel() const
{
	if (bPhotoMode)
	{
		return TEXT("PHOTO MODE - path tracer 256 spp");
	}
	return Mode == ECatRenderMode::PathTracer
		? FString::Printf(TEXT("Mode 1: Path Tracer %d spp + NNE denoise, TSR 67%%"), SPP)
		: FString(TEXT("Mode 2: Lumen HWRT hit lighting + MegaLights, TSR 75%"));
}

void UCatGraphicsSubsystem::BeginAutoSelect(float Seconds, float ThresholdFps)
{
	FString Forced;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatRenderMode="), Forced))
	{
		ApplyMode(Forced.TrimStartAndEnd() == TEXT("1") ? ECatRenderMode::PathTracer : ECatRenderMode::LumenHWRT);
		return;
	}
	ApplyMode(ECatRenderMode::PathTracer);
	bAutoSelecting = true;
	AutoTime = 0.f;
	AutoDuration = Seconds;
	AutoThreshold = ThresholdFps;
	BeginMeasure();
}

void UCatGraphicsSubsystem::BeginMeasure()
{
	Samples.Reset();
	bMeasuring = true;
}

float UCatGraphicsSubsystem::EndMeasure(float* OutP95Ms)
{
	bMeasuring = false;
	if (Samples.Num() == 0)
	{
		return 0.f;
	}
	double Sum = 0.0;
	for (float S : Samples) Sum += S;
	TArray<float> Sorted = Samples;
	Sorted.Sort();
	if (OutP95Ms)
	{
		*OutP95Ms = Sorted[FMath::Clamp((int32)(Sorted.Num() * 0.95f), 0, Sorted.Num() - 1)] * 1000.f;
	}
	return (float)(Samples.Num() / Sum);
}

void UCatGraphicsSubsystem::Tick(float DeltaTime)
{
	const float Real = FApp::GetDeltaTime();
	if (Real > 0.f)
	{
		SmoothedFps = FMath::Lerp(SmoothedFps <= 0.f ? 1.f / Real : SmoothedFps, 1.f / Real, 0.05f);
		if (bMeasuring && Real < 1.f)
		{
			Samples.Add(Real);
		}
	}
	if (Mode == ECatRenderMode::PathTracer && GetGameInstance() && TwinWorld.Get() != GetGameInstance()->GetWorld())
	{
		SwapPathTracerTwins(true);  // Mode 1 was applied before this world's components existed (startup / level change)
	}
	if (bAutoSelecting)
	{
		AutoTime += Real;
		if (AutoTime >= AutoDuration)
		{
			bAutoSelecting = false;
			// ignore the first second (shader warm-up / denoiser history)
			const int32 Skip = FMath::Min(Samples.Num() / 4, 60);
			Samples.RemoveAt(0, Skip);
			AutoFps = EndMeasure();
			const ECatRenderMode Pick = AutoFps >= AutoThreshold ? ECatRenderMode::PathTracer : ECatRenderMode::LumenHWRT;
			UE_LOG(LogCatSim, Log, TEXT("Render auto-select: Mode 1 measured %.1f fps -> %s"), AutoFps, Pick == ECatRenderMode::PathTracer ? TEXT("Mode 1") : TEXT("Mode 2"));
			ApplyMode(Pick);
		}
	}
}
