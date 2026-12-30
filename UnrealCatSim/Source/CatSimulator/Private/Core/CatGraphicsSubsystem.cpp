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
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"
#include "ShowFlags.h"
#include "LawnGrassManager.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "RHIGlobals.h"
#include "RenderUtils.h"
#include "Engine/PostProcessVolume.h"
#include "CatCharacter.h"

namespace CatQualityCal
{
	// Launch calibration: frames are timed only while nothing compiles or streams, after a short warm-up at each level.
	constexpr float WarmSeconds = 2.f;
	constexpr float MeasureSeconds = 3.f;
	// Frames counted over the window, and the 95th-percentile frame (stutter). Set against the RTX PRO 2000 laptop
	// (8 GB), which plays well at High: forced to measure, it ran the loading view at 45 fps on Medium (p95 25 ms).
	// The loading view is lighter than the busiest gameplay views (the street), hence the margins.
	constexpr float HighMinFps = 30.f, HighMaxP95Ms = 45.f;
	constexpr float MediumMinFps = 25.f, MediumMaxP95Ms = 50.f;
	// A machine started at Medium that runs it this fast also tries High.
	constexpr float TryHighFps = 40.f, TryHighMaxP95Ms = 33.f;
	// Hardware that always gets High: a discrete GPU with hardware ray tracing and at least this much of its own memory
	// (8 GB cards report a little under 8192 MB).
	constexpr uint64 GuaranteedVramMB = 7680;
}

UCatGraphicsSubsystem* UCatGraphicsSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UCatGraphicsSubsystem>() : nullptr;
}

void UCatGraphicsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const uint64 VramMB = GRHIGlobals.GpuInfo.DedicatedVideoMemory / (1024ull * 1024ull);
	const bool bIntegrated = GRHIDeviceIsIntegrated;
	const bool bRT = IsRayTracingEnabled();
	bHardwareGuaranteed = !bIntegrated && bRT && VramMB >= CatQualityCal::GuaranteedVramMB;
	HardwareSummary = FString::Printf(TEXT("%s, %s GPU, %llu MB own memory, hardware ray tracing %s"), *GRHIAdapterName,
		bIntegrated ? TEXT("integrated") : TEXT("discrete"), VramMB, bRT ? TEXT("on") : TEXT("off"));
	// -CatQualityCalibrate: measure even on hardware that qualifies for High (testing the calibration)
	if (FParse::Param(FCommandLine::Get(), TEXT("CatQualityCalibrate")))
	{
		bHardwareGuaranteed = false;
	}
	// Auto starts guaranteed hardware at High and everything else at Medium; the loading screen then measures.
	AutoQuality = bHardwareGuaranteed ? ECatQuality::High : ECatQuality::Medium;
	bAutoQuality = true;
	Quality = AutoQuality;
	// -CatQuality=Low|Medium|High|Auto. Verification runs default to High: their checks and captures are the
	// Cycles-matched look, and they have no loading screen to calibrate in.
	FString Arg;
	const bool bArg = FParse::Value(FCommandLine::Get(), TEXT("CatQuality="), Arg);
	if (!bArg && FParse::Param(FCommandLine::Get(), TEXT("CatVerify")))
	{
		Arg = TEXT("High");
	}
	if (Arg.Equals(TEXT("Low"), ESearchCase::IgnoreCase)) { SetQualitySetting(false, ECatQuality::Low); }
	else if (Arg.Equals(TEXT("Medium"), ESearchCase::IgnoreCase)) { SetQualitySetting(false, ECatQuality::Medium); }
	else if (Arg.Equals(TEXT("High"), ESearchCase::IgnoreCase)) { SetQualitySetting(false, ECatQuality::High); }
	UE_LOG(LogCatSim, Log, TEXT("Graphics quality: %s -> %s%s"), *HardwareSummary, *GetQualitySettingLabel(),
		bAutoQuality && bHardwareGuaranteed ? TEXT(" (qualifies for High, no measurement)") : bAutoQuality ? TEXT(" (measured by the loading screen)") : TEXT(""));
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

void UCatGraphicsSubsystem::SetTierCVar(const TCHAR* Name, const FString& Value)
{
	if (!TierOriginals.Contains(Name))
	{
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			TierOriginals.Add(Name, V->GetString());
		}
	}
	SetCVar(Name, Value);
}

void UCatGraphicsSubsystem::RestoreTierCVars()
{
	for (const TPair<FString, FString>& P : TierOriginals)
	{
		SetCVar(*P.Key, P.Value);
	}
}

void UCatGraphicsSubsystem::ApplyQualityOverrides()
{
	if (Quality == ECatQuality::High)
	{
		return;
	}
	// Medium: keeps Lumen's hit lighting (the Cycles-matched GI and reflections); drops ray-traced translucency (glass
	// uses the raster path with front-layer reflections), the second reflection bounce and some render resolution.
	SetTierCVar(TEXT("r.RayTracedTranslucency.Allowed"), 0);
	SetTierCVar(TEXT("r.Lumen.Reflections.MaxBounces"), 1);
	SetTierCVar(TEXT("r.ScreenPercentage"), 66);
	if (Quality != ECatQuality::Low)
	{
		return;
	}
	// Low: Lumen lights its ray hits from the surface cache instead of shading each hit, at the engine's default
	// radiosity budget (which also settles faster), with fewer screen probes and half-resolution reflections; softer
	// shadows, half-resolution TSR input, one mip smaller textures (less memory) and a 30 fps cap for even pacing.
	SetTierCVar(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 0);
	SetTierCVar(TEXT("r.LumenScene.Radiosity.ProbeSpacing"), 4);
	SetTierCVar(TEXT("r.LumenScene.Radiosity.HemisphereProbeResolution"), 4);
	SetTierCVar(TEXT("r.LumenScene.Radiosity.Temporal.MaxFramesAccumulated"), 4);
	SetTierCVar(TEXT("r.Lumen.ScreenProbeGather.DownsampleFactor"), 32);
	SetTierCVar(TEXT("r.Lumen.Reflections.DownsampleFactor"), 2);
	SetTierCVar(TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional"), 1.f);
	SetTierCVar(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal"), 1.f);
	SetTierCVar(TEXT("r.ScreenPercentage"), 50);
	SetTierCVar(TEXT("r.Streaming.MipBias"), 1);
	SetTierCVar(TEXT("r.DepthOfFieldQuality"), 0);
	SetTierCVar(TEXT("t.MaxFPS"), 30);
}

void UCatGraphicsSubsystem::ApplyGrassQuality() const
{
	// Low: shorter grass draw distance, no grass shadows and no grass in the ray-tracing scene. The path tracer
	// (photo mode) always gets the full grass.
	const bool bReduced = Quality == ECatQuality::Low && Mode == ECatRenderMode::LumenHWRT;
	UWorld* W = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
	if (!W)
	{
		return;
	}
	for (TActorIterator<ALawnGrassManager> It(W); It; ++It)
	{
		It->SetReducedDetail(bReduced);
	}
}

void UCatGraphicsSubsystem::ReapplyQuality()
{
	if (Mode == ECatRenderMode::LumenHWRT && !bPhotoMode)
	{
		ApplyMode(ECatRenderMode::LumenHWRT);
	}
}

const TCHAR* UCatGraphicsSubsystem::QualityName(ECatQuality Q)
{
	return Q == ECatQuality::Low ? TEXT("Low") : Q == ECatQuality::Medium ? TEXT("Medium") : TEXT("High");
}

void UCatGraphicsSubsystem::SetQualitySetting(bool bAuto, ECatQuality Manual)
{
	bAutoQuality = bAuto;
	const ECatQuality Next = bAuto ? AutoQuality : Manual;
	if (Next != Quality)
	{
		Quality = Next;
		ReapplyQuality();
	}
	UE_LOG(LogCatSim, Log, TEXT("Graphics quality setting -> %s"), *GetQualitySettingLabel());
}

void UCatGraphicsSubsystem::CycleQualitySetting()
{
	if (bAutoQuality) { SetQualitySetting(false, ECatQuality::High); }
	else if (Quality == ECatQuality::High) { SetQualitySetting(false, ECatQuality::Medium); }
	else if (Quality == ECatQuality::Medium) { SetQualitySetting(false, ECatQuality::Low); }
	else { SetQualitySetting(true, AutoQuality); }
}

FString UCatGraphicsSubsystem::GetQualitySettingLabel() const
{
	return bAutoQuality ? FString::Printf(TEXT("Graphics: Auto (%s)"), QualityName(Quality))
		: FString::Printf(TEXT("Graphics: %s"), QualityName(Quality));
}

bool UCatGraphicsSubsystem::BeginCalibration()
{
	if (!bAutoQuality || bHardwareGuaranteed || bCalibrated)
	{
		return false;
	}
	bCalibrating = true;
	CalWarm = CalSum = 0.f;
	CalFrames.Reset();
	CalRuns = 0;
	return true;
}

void UCatGraphicsSubsystem::FinishCalibration(ECatQuality Q, const FString& Why)
{
	bCalibrating = false;
	bCalibrated = true;
	AutoQuality = Q;
	UE_LOG(LogCatSim, Log, TEXT("Graphics quality: Auto -> %s (%s)"), QualityName(Q), *Why);
	if (bAutoQuality && Q != Quality)
	{
		Quality = Q;
		ReapplyQuality();
	}
}

ECatCalibration UCatGraphicsSubsystem::UpdateCalibration(float RealDeltaSeconds, bool bClear)
{
	if (!bCalibrating)
	{
		return ECatCalibration::Done;
	}
	if (!bAutoQuality)
	{
		FinishCalibration(Quality, TEXT("a level was chosen by hand"));
		return ECatCalibration::Done;
	}
	if (!bClear)
	{
		// a frame that waits on shader compiles or streaming says nothing about the GPU: start the window again
		CalWarm = CalSum = 0.f;
		CalFrames.Reset();
		return ECatCalibration::Measuring;
	}
	CalWarm += RealDeltaSeconds;
	if (CalWarm < CatQualityCal::WarmSeconds)
	{
		return ECatCalibration::Measuring;
	}
	CalFrames.Add(RealDeltaSeconds);
	CalSum += RealDeltaSeconds;
	if (CalSum < CatQualityCal::MeasureSeconds)
	{
		return ECatCalibration::Measuring;
	}
	TArray<float> Sorted = CalFrames;
	Sorted.Sort();
	const float MeasuredFps = (float)CalFrames.Num() / CalSum;
	const float P95Ms = 1000.f * Sorted[FMath::FloorToInt(0.95f * (float)(Sorted.Num() - 1))];
	const ECatQuality Q = Quality;
	const bool bPass = Q == ECatQuality::High ? (MeasuredFps >= CatQualityCal::HighMinFps && P95Ms <= CatQualityCal::HighMaxP95Ms)
		: Q == ECatQuality::Medium ? (MeasuredFps >= CatQualityCal::MediumMinFps && P95Ms <= CatQualityCal::MediumMaxP95Ms) : true;
	++CalRuns;
	const FString Result = FString::Printf(TEXT("%s measured %.1f fps, 95th-percentile frame %.1f ms: %s"), QualityName(Q), MeasuredFps, P95Ms,
		bPass ? TEXT("pass") : TEXT("too slow"));
	UE_LOG(LogCatSim, Log, TEXT("Graphics quality calibration: %s"), *Result);
	CalWarm = CalSum = 0.f;
	CalFrames.Reset();
	const ECatQuality Before = Quality;
	if (bPass)
	{
		bPassed[(int32)Q] = true;
		if (Q == ECatQuality::Medium && !bFailed[(int32)ECatQuality::High] && CalRuns < 3
			&& MeasuredFps >= CatQualityCal::TryHighFps && P95Ms <= CatQualityCal::TryHighMaxP95Ms)
		{
			Quality = ECatQuality::High;  // fast enough to try High
			ReapplyQuality();
			return ECatCalibration::Changed;
		}
		FinishCalibration(Q, Result);
	}
	else
	{
		bFailed[(int32)Q] = true;
		const ECatQuality Lower = (ECatQuality)((int32)Q - 1);
		if (Lower == ECatQuality::Low || bPassed[(int32)Lower])
		{
			FinishCalibration(Lower, Result);  // Low needs no measurement: it is the floor
		}
		else
		{
			Quality = Lower;
			ReapplyQuality();
			return ECatCalibration::Changed;
		}
	}
	return Quality != Before ? ECatCalibration::Changed : ECatCalibration::Done;
}

FString UCatGraphicsSubsystem::GetCalibrationText() const
{
	if (CalWarm < CatQualityCal::WarmSeconds)
	{
		return FString::Printf(TEXT("Measuring graphics performance at %s"), QualityName(Quality));
	}
	return FString::Printf(TEXT("Measuring graphics performance at %s (%.0f / %.0f s)"), QualityName(Quality),
		FMath::Min(CalSum, CatQualityCal::MeasureSeconds), CatQualityCal::MeasureSeconds);
}

void UCatGraphicsSubsystem::ApplyMode(ECatRenderMode NewMode)
{
	Mode = NewMode;
	RestoreTierCVars();  // back to the High values; the gameplay branch re-applies the level's overrides
	if (UWorld* W = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr)
	{
		for (TActorIterator<ACatCharacter> It(W); It; ++It)
		{
			It->RefreshFur();
		}
	}
	if (Mode == ECatRenderMode::PathTracer)
	{
		// Path tracer: photo mode (and the verification's reference captures, which set their own sample count) -
		// a paused, still frame accumulated to 256 spp and denoised once by NNE on the last sample.
		SetCVar(TEXT("r.PathTracing.SamplesPerPixel"), 256);
		SetCVar(TEXT("r.PathTracing.ProgressDisplay"), 0);
		SetCVar(TEXT("r.PathTracing.Denoiser"), 1);
		SetCVar(TEXT("r.PathTracing.SpatialDenoiser"), 1);
		SetCVar(TEXT("r.PathTracing.Denoiser.Name"), FString(TEXT("NNEDenoiser")));
		SetCVar(TEXT("r.PathTracing.TemporalDenoiser"), 0);
		SetCVar(TEXT("r.PathTracing.TemporalDenoiser.mode"), 1);
		SetCVar(TEXT("r.PathTracing.MaxBounces"), 16); // Cycles scene: max_bounces 16 (diffuse 10)
		// Clamp is relative to exposure; Cycles clamps indirect at 30 absolute = 36*2^ev pre-exposed
		// (33 outdoors .. ~1400 deep interiors). 512 keeps sun-bounce GI in rooms without outdoor fireflies.
		SetCVar(TEXT("r.PathTracing.MaxPathIntensity"), 512.f);
		SetCVar(TEXT("r.PathTracing.ApproximateCaustics"), 1);
		SetCVar(TEXT("r.PathTracing.MISMode"), 2);
		SetCVar(TEXT("r.AntiAliasingMethod"), 4);
		SetCVar(TEXT("r.ScreenPercentage"), 100);
		SetPathTracingShowFlag(true);
	}
	else
	{
		// Gameplay: Lumen HWRT with hit lighting for GI + reflections (5.9: LightingMode 1), MegaLights, RT translucency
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
		// Surface-cache radiosity (the bounce light Lumen's GI rays and every reflection-ray hit read): probes every
		// 2 texels instead of 4, 8x8 instead of 4x4 rays per probe and 16 instead of 4 accumulated frames. The 16-ray
		// default probes undersample small bright windows, which shows as ring-shaped sparkles on surfaces seen in
		// mirrors (Cam_19 cabinet); converged A/B on Cam_19 / Cam_22: dE 6.87 -> 5.49 / 9.24 -> 9.01, mirror dE
		// 9.62 -> 7.51, +3.4 ms/frame. Costs convergence time: ~25 s after a teleport instead of ~10 s.
		// The radiosity trace atlas is AtlasSize / ProbeSpacing * HemisphereProbeResolution = 16384 here, the texture
		// limit - a larger surface-cache atlas with these settings breaks Lumen's scene lighting.
		SetCVar(TEXT("r.LumenScene.Radiosity.ProbeSpacing"), 2);
		SetCVar(TEXT("r.LumenScene.Radiosity.HemisphereProbeResolution"), 8);
		SetCVar(TEXT("r.LumenScene.Radiosity.Temporal.MaxFramesAccumulated"), 16);
		SetCVar(TEXT("r.MegaLights.Allowed"), 1);
		SetCVar(TEXT("r.Shadow.Virtual.Enable"), 1);
		SetCVar(TEXT("r.RayTracing.Shadows"), 1);
		SetCVar(TEXT("r.AntiAliasingMethod"), 4);
		SetCVar(TEXT("r.ScreenPercentage"), 75);
		ApplyQualityOverrides();
	}
	SwapPathTracerTwins(Mode == ECatRenderMode::PathTracer);
	ApplyGrassQuality();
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
	// restore whatever an earlier path-tracer run swapped (only slots still holding the twin we set)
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
	if (Mode == ECatRenderMode::PathTracer)
	{
		return TEXT("Path tracer 256 spp + NNE denoise");
	}
	const TCHAR* Auto = bAutoQuality ? TEXT(" (auto)") : TEXT("");
	switch (Quality)
	{
	case ECatQuality::Low:
		return FString::Printf(TEXT("Low%s - Lumen surface cache + MegaLights, TSR 50%%, 30 fps cap"), Auto);
	case ECatQuality::Medium:
		return FString::Printf(TEXT("Medium%s - Lumen HWRT hit lighting + MegaLights, raster glass, TSR 66%%"), Auto);
	default:
		return FString::Printf(TEXT("High%s - Lumen HWRT hit lighting + MegaLights, TSR 75%%"), Auto);
	}
}

void UCatGraphicsSubsystem::Tick(float DeltaTime)
{
	// Frames counted over the last second, plus its longest frame. (An average of 1/frame time would mostly
	// report the fast frames: nine 15 ms frames and one 500 ms stall read as 60 fps, while 16 frames really showed.)
	const float Real = (float)FApp::GetDeltaTime();
	if (Real > 0.f)
	{
		RecentFrames.Add(Real);
		RecentSum += Real;
		while (RecentFrames.Num() > 1 && RecentSum - RecentFrames[0] >= 1.f)
		{
			RecentSum -= RecentFrames[0];
			RecentFrames.RemoveAt(0, EAllowShrinking::No);
		}
		float Worst = 0.f;
		for (const float F : RecentFrames)
		{
			Worst = FMath::Max(Worst, F);
		}
		Fps = (float)RecentFrames.Num() / FMath::Max(RecentSum, 1e-4f);
		WorstFrameMs = 1000.f * Worst;
	}
	if (Mode == ECatRenderMode::PathTracer && GetGameInstance() && TwinWorld.Get() != GetGameInstance()->GetWorld())
	{
		SwapPathTracerTwins(true);  // the path tracer was applied before this world's components existed (startup / level change)
	}
	UpdateFurDenoise();
}

void UCatGraphicsSubsystem::UpdateFurDenoise()
{
	// Shell-fur filter (M_CatFurDenoise, before TSR) on the level's unbound post-process volume, in the Lumen mode
	// only: the path tracer wears strand fur and denoises its own frames. -CatNoFurDenoise leaves it off (A/B
	// comparisons). Only while a cat wears shell fur; looked up once a second.
	UWorld* W = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
	if (W && (W != FurDenoiseWorld.Get() || W->GetRealTimeSeconds() >= FurDenoiseNextCheck))
	{
		FurDenoiseNextCheck = W->GetRealTimeSeconds() + 1.0;
		bShellFurInWorld = false;
		for (TActorIterator<ACatCharacter> It(W); It && !bShellFurInWorld; ++It)
		{
			bShellFurInWorld = It->WantsFurFilter();
		}
	}
	const bool bWant = Mode == ECatRenderMode::LumenHWRT && bShellFurInWorld && !FParse::Param(FCommandLine::Get(), TEXT("CatNoFurDenoise"));
	if (!W || (W == FurDenoiseWorld.Get() && bWant == bFurDenoiseOn))
	{
		return;
	}
	if (!FurDenoiseMat)
	{
		FurDenoiseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/PostProcess/M_CatFurDenoise.M_CatFurDenoise"), nullptr, LOAD_Quiet | LOAD_NoWarn);
		// -CatFurDenoiseDebug: paint the fur mask instead (fur pixels green)
		if (FurDenoiseMat && FParse::Param(FCommandLine::Get(), TEXT("CatFurDenoiseDebug")))
		{
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(FurDenoiseMat, this);
			MID->SetScalarParameterValue(TEXT("Debug"), 1.f);
			FurDenoiseMat = MID;
		}
	}
	int32 Volumes = 0;
	for (TActorIterator<APostProcessVolume> It(W); It && FurDenoiseMat; ++It)
	{
		if (!It->bUnbound)
		{
			continue;
		}
		TArray<FWeightedBlendable>& A = It->Settings.WeightedBlendables.Array;
		A.RemoveAll([this](const FWeightedBlendable& B) { return B.Object == FurDenoiseMat; });
		if (bWant)
		{
			A.Add(FWeightedBlendable(1.f, FurDenoiseMat));
		}
		++Volumes;
	}
	FurDenoiseWorld = W;
	bFurDenoiseOn = bWant;
	UE_LOG(LogCatSim, Log, TEXT("Fur denoise %s (%d volume(s)%s)"), bWant ? TEXT("on") : TEXT("off"), Volumes,
		FurDenoiseMat ? TEXT("") : TEXT(", material missing"));
}
