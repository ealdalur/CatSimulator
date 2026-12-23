#include "CatLoadingSubsystem.h"
#include "CatGraphicsSubsystem.h"
#include "CatTypes.h"
#include "ContentStreaming.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/PlayerController.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "MoviePlayer.h"
#include "PipelineStateCache.h"
#include "SceneViewExtension.h"
#include "ShaderCompiler.h"
#include "ShaderPipelineCache.h"
#include "Styling/CoreStyle.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Text/STextBlock.h"
#if WITH_EDITOR
#include "StaticMeshCompiler.h"
#include "TextureCompiler.h"
#endif

namespace CatLoading
{
	constexpr int32 NumSteps = 5;                 // House .. Settle
	// Path-traced frames that produced a sample = the ray-tracing pipelines exist and run.
	constexpr int32 PathTracerWarmFrames = 30;
	constexpr float RayTracingTimeoutSeconds = 240.f;
	constexpr float MaxQueueWaitSeconds = 900.f;  // a stuck compile queue must not keep the screen up forever
	constexpr float LumenWarmSeconds = 3.f;
	// Lumen's surface cache converges in ~25 s with the 16-frame radiosity accumulation (CatGraphicsSubsystem); 20 s
	// is within ~0.1 EV of converged, the rest settles unnoticed while the player is on the selection screen.
	constexpr float LumenSettleSeconds = 20.f;
	constexpr float StreamingTimeoutSeconds = 60.f;
	constexpr float SettleTimeoutSeconds = 60.f;
	constexpr float FadeSeconds = 0.5f;
}

// Counts rendered frames in which the path tracer produced a sample. While its ray-tracing pipelines compile the pass
// is skipped and the view's sample index stays at 0.
class FCatLoadingPathTracerProbe : public FSceneViewExtensionBase
{
public:
	FCatLoadingPathTracerProbe(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister) {}
	virtual void PostRenderView_RenderThread(FRDGBuilder& GraphBuilder, FSceneView& InView) override
	{
		if (InView.State && InView.Family && InView.Family->EngineShowFlags.PathTracing && InView.State->GetPathTracingSampleIndex() > 0)
		{
			Frames.fetch_add(1);
		}
	}
	std::atomic<int32> Frames{ 0 };
};

// The loading screen itself: title, step line, overall bar, detail line ("Compiling shaders 812 / 5,904") and a thin
// bar for the detail counter. Unset progress values show Slate's animated marquee (used during the blocking load).
class SCatLoadingScreen : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SCatLoadingScreen) {}
		SLATE_ATTRIBUTE(FText, Step)
		SLATE_ATTRIBUTE(FText, Detail)
		SLATE_ATTRIBUTE(TOptional<float>, Progress)
		SLATE_ATTRIBUTE(TOptional<float>, DetailProgress)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		const FLinearColor Text(0.92f, 0.90f, 0.86f), Dim(0.58f, 0.57f, 0.55f), Accent(0.96f, 0.66f, 0.22f);
		ChildSlot
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.011f, 0.011f, 0.014f, 1.f))
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(760.f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 40.f)
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("CAT SIMULATOR")))
						.Font(FCoreStyle::GetDefaultFontStyle("Bold", 46)).ColorAndOpacity(Text)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)
					[
						SNew(STextBlock).Text(Args._Step).Font(FCoreStyle::GetDefaultFontStyle("Regular", 20)).ColorAndOpacity(Text)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 16.f)
					[
						SNew(SBox).HeightOverride(14.f)
						[
							SNew(SProgressBar).Percent(Args._Progress).FillColorAndOpacity(Accent)
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
					[
						SNew(STextBlock).Text(Args._Detail).Font(FCoreStyle::GetDefaultFontStyle("Regular", 14)).ColorAndOpacity(Dim)
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox).HeightOverride(4.f)
						[
							SNew(SProgressBar).Percent(Args._DetailProgress).FillColorAndOpacity(Dim)
						]
					]
				]
			]
		];
	}
};

UCatLoadingSubsystem* UCatLoadingSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UCatLoadingSubsystem>() : nullptr;
}

bool UCatLoadingSubsystem::IsLoading(const UObject* WorldContext)
{
	const UCatLoadingSubsystem* L = Get(WorldContext);
	return L && L->IsActive();
}

void UCatLoadingSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	// verification runs drive their own warm-up and must capture the bare viewport
	bEnabled = !GIsEditor && !IsRunningCommandlet() && FApp::CanEverRender()
		&& !FParse::Param(FCommandLine::Get(), TEXT("CatVerify")) && !FParse::Param(FCommandLine::Get(), TEXT("NoCatLoading"));
	if (!bEnabled)
	{
		return;
	}
	bActive = true;
	CompiledAtLaunch = GShaderCompilerStats ? GShaderCompilerStats->GetTotalShadersCompiled() : 0;
	Probe = FSceneViewExtensions::NewExtension<FCatLoadingPathTracerProbe>();
	PreLoadHandle = FCoreUObjectDelegates::PreLoadMap.AddUObject(this, &UCatLoadingSubsystem::OnPreLoadMap);
	PostLoadHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UCatLoadingSubsystem::OnPostLoadMap);
	// The MoviePlayer starts on PreLoadMap only if a loading screen is already set up, and its PreLoadMap handler is
	// registered before ours - so the first map load's screen is configured here, before the game's first LoadMap.
	OnPreLoadMap(FString());
}

void UCatLoadingSubsystem::Deinitialize()
{
	FCoreUObjectDelegates::PreLoadMap.Remove(PreLoadHandle);
	FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(PostLoadHandle);
	RemoveOverlay();
	Probe.Reset();
	bActive = false;
	Super::Deinitialize();
}

void UCatLoadingSubsystem::OnPreLoadMap(const FString& MapName)
{
	if (!bActive || !IsMoviePlayerEnabled() || !GetMoviePlayer())
	{
		return;
	}
	// drawn by the MoviePlayer's own thread while the game thread is blocked in LoadMap: static text + marquee bar
	FLoadingScreenAttributes A;
	A.bAutoCompleteWhenLoadingCompletes = true;
	A.MinimumLoadingScreenDisplayTime = 0.f;
	A.WidgetLoadingScreen = SNew(SCatLoadingScreen)
		.Step(FText::FromString(FString::Printf(TEXT("Step 1 of %d  -  Loading the house"), CatLoading::NumSteps)))
		.Detail(FText::FromString(TEXT("Reading the map, meshes, materials and textures")));
	GetMoviePlayer()->SetupLoadingScreen(A);
}

void UCatLoadingSubsystem::OnPostLoadMap(UWorld* World)
{
	// on screen before the world's first frame is presented (the MoviePlayer hands the window back afterwards)
	if (bActive && World && World->IsGameWorld())
	{
		ShowOverlay();
	}
}

void UCatLoadingSubsystem::ShowOverlay()
{
	UGameViewportClient* VC = GetGameInstance() ? GetGameInstance()->GetGameViewportClient() : nullptr;
	if (Overlay.IsValid() || !VC)
	{
		return;
	}
	Overlay = SNew(SCatLoadingScreen)
		.Step_UObject(this, &UCatLoadingSubsystem::GetStepText)
		.Detail_UObject(this, &UCatLoadingSubsystem::GetDetailText)
		.Progress_UObject(this, &UCatLoadingSubsystem::GetProgress)
		.DetailProgress_UObject(this, &UCatLoadingSubsystem::GetDetailProgress);
	VC->AddViewportWidgetContent(Overlay.ToSharedRef(), 10000); // above the HUD and selection widgets
	DetailText = FText::FromString(TEXT("Starting the world"));
	UE_LOG(LogCatSim, Log, TEXT("Loading screen: overlay up, waiting for the selection stage"));
}

void UCatLoadingSubsystem::RemoveOverlay()
{
	UGameViewportClient* VC = GetGameInstance() ? GetGameInstance()->GetGameViewportClient() : nullptr;
	if (Overlay.IsValid() && VC)
	{
		VC->RemoveViewportWidgetContent(Overlay.ToSharedRef());
	}
	Overlay.Reset();
}

bool UCatLoadingSubsystem::BeginWarmup(APlayerController* PC)
{
	if (!bActive)
	{
		return false;
	}
	Player = PC;
	ShowOverlay(); // in case the map was not loaded through LoadMap (e.g. a seamless start)
	Enter(EStep::RayTracing);
	return true;
}

void UCatLoadingSubsystem::Enter(EStep Next)
{
	Step = Next;
	StepTime = 0.f;
	StepFrac = 0.f;
	PTFramesAtStep = Probe.IsValid() ? Probe->Frames.load() : 0;
	UCatGraphicsSubsystem* G = GetGameInstance() ? GetGameInstance()->GetSubsystem<UCatGraphicsSubsystem>() : nullptr;
	if (Next == EStep::RayTracing && G)
	{
		// Hidden path tracer first. Lumen's ray-tracing pipeline holds the hit shader of every loaded material, and that
		// set keeps growing for a while after the map load; Lumen relinks its full pipeline at each change (246 relinks,
		// up to 6 s each, ~100 s on the laptop). The path tracer builds partial pipelines that link cheaply, so it runs
		// while the set fills, and Lumen then links once (~25 s total). It also gets photo mode ready.
		G->ApplyMode(ECatRenderMode::PathTracer);
	}
	if (Next == EStep::Lumen)
	{
		LumenTime = 0.f;
		if (G)
		{
			G->ApplyMode(ECatRenderMode::LumenHWRT);
		}
	}
	if (Next == EStep::Settle && G && G->BeginCalibration())
	{
		// Auto graphics level on hardware that does not qualify for High outright: frames are timed during the first
		// seconds of the settle. Timing does not disturb the lighting; a level change does (Lumen and TSR rebuild their
		// history under the new settings), so the settle restarts after one.
		UE_LOG(LogCatSim, Log, TEXT("Loading screen: measuring the graphics level"));
	}
	static const TCHAR* Names[] = { TEXT("house"), TEXT("ray tracing"), TEXT("lumen"), TEXT("streaming"), TEXT("settle"), TEXT("fade"), TEXT("done") };
	UE_LOG(LogCatSim, Log, TEXT("Loading screen: step %s"), Names[(int32)Next]);
}

FText UCatLoadingSubsystem::GetStepText() const
{
	static const TCHAR* Titles[] = {
		TEXT("Loading the house"), TEXT("Preparing ray tracing"), TEXT("Preparing Lumen"), TEXT("Streaming textures"), TEXT("Settling the lighting"),
		TEXT("Ready"), TEXT("Ready") };
	const int32 Index = FMath::Min((int32)Step, CatLoading::NumSteps - 1);
	return FText::FromString(FString::Printf(TEXT("Step %d of %d  -  %s"), Index + 1, CatLoading::NumSteps, Titles[(int32)Step]));
}

TOptional<float> UCatLoadingSubsystem::GetProgress() const
{
	if (Step >= EStep::Fade)
	{
		return 1.f;
	}
	return ((float)(int32)Step + FMath::Clamp(StepFrac, 0.f, 1.f)) / (float)CatLoading::NumSteps;
}

bool UCatLoadingSubsystem::UpdateQueues(float DeltaSeconds)
{
	const int32 Sh = GShaderCompilingManager ? GShaderCompilingManager->GetNumRemainingJobs() : 0;
	// The job counter includes jobs the shader cache / DDC answers without compiling; the stats count real compiles.
	const uint32 Compiled = GShaderCompilerStats ? GShaderCompilerStats->GetTotalShadersCompiled() : 0;
	if (Shaders.Peak == 0)
	{
		CompiledAtBurst = Compiled;
	}
	int32 Tx = 0, Me = 0;
#if WITH_EDITOR
	// the editor binary under -game builds uncooked textures / meshes on demand (a packaged build ships them cooked)
	Tx = FTextureCompilingManager::Get().GetNumRemainingTextures();
	Me = FStaticMeshCompilingManager::Get().GetNumRemainingMeshes();
#endif
	const int32 Ps = (int32)PipelineStateCache::NumActivePrecacheRequests() + (int32)FShaderPipelineCache::NumPrecompilesRemaining();
	const float FS = Shaders.Frac(Sh), FT = Textures.Frac(Tx), FM = Meshes.Frac(Me), FP = Pipelines.Frac(Ps);
	auto Show = [this, DeltaSeconds](const TCHAR* What, FCounter& C, int32 Remaining, float Frac)
	{
		C.WaitSeconds += DeltaSeconds;
		DetailText = FText::Format(FText::FromString(TEXT("{0} {1} / {2}")), FText::FromString(What),
			FText::AsNumber(C.Peak - Remaining), FText::AsNumber(C.Peak));
		DetailFrac = Frac;
	};
	if (Sh > 0) { Show(Compiled > CompiledAtBurst ? TEXT("Compiling shaders") : TEXT("Loading cached shaders"), Shaders, Sh, FS); return true; }
	if (Tx > 0) { Show(TEXT("Building textures"), Textures, Tx, FT); return true; }
	if (Me > 0) { Show(TEXT("Building meshes"), Meshes, Me, FM); return true; }
	if (Ps > 0) { Show(TEXT("Preparing GPU pipelines"), Pipelines, Ps, FP); return true; }
	DetailFrac = -1.f;
	return false;
}

void UCatLoadingSubsystem::Tick(float DeltaTime)
{
	const float Real = FMath::Clamp((float)FApp::GetDeltaTime(), 0.f, 0.25f);
	StepTime += Real;
	const bool bQueued = UpdateQueues(Real);
	if (bQueued)
	{
		QueueWaitTime += Real;
	}
	const bool bClear = !bQueued || QueueWaitTime > CatLoading::MaxQueueWaitSeconds;
	// Lumen surface-cache convergence time: counted only while nothing is compiling (a frame waiting on pipelines
	// renders with fallbacks and does not converge the radiosity)
	if (!bQueued) { LumenTime += Real; }

	switch (Step)
	{
	case EStep::House:
		StepFrac = 0.9f;
		if (!bQueued) { DetailText = FText::FromString(TEXT("Starting the world")); }
		break;
	case EStep::RayTracing:
	{
		const int32 PTFrames = (Probe.IsValid() ? Probe->Frames.load() : 0) - PTFramesAtStep;
		StepFrac = FMath::Min(1.f, (float)PTFrames / CatLoading::PathTracerWarmFrames);
		if (!bQueued)
		{
			DetailText = FText::FromString(PTFrames > 0
				? FString::Printf(TEXT("Ray tracing the first frames (%d / %d)"), FMath::Min(PTFrames, CatLoading::PathTracerWarmFrames), CatLoading::PathTracerWarmFrames)
				: FString(TEXT("Building the ray-tracing pipelines")));
		}
		if ((bClear && PTFrames >= CatLoading::PathTracerWarmFrames && StepTime > 2.f) || StepTime > CatLoading::RayTracingTimeoutSeconds)
		{
			Enter(EStep::Lumen);
		}
		break;
	}
	case EStep::Lumen:
		StepFrac = FMath::Min(1.f, StepTime / CatLoading::LumenWarmSeconds);
		if (!bQueued) { DetailText = FText::FromString(TEXT("Building the Lumen scene (surface cache, radiosity)")); }
		if (bClear && StepTime >= CatLoading::LumenWarmSeconds)
		{
			Enter(EStep::Streaming);
		}
		break;
	case EStep::Streaming:
	{
		const int32 Wanting = IStreamingManager::Get().GetNumWantingResources();
		const float F = Streaming.Frac(Wanting);
		StepFrac = Wanting > 0 ? F : FMath::Min(1.f, StepTime);
		if (!bQueued)
		{
			DetailText = Wanting > 0
				? FText::Format(FText::FromString(TEXT("Streaming textures and meshes {0} / {1}")), FText::AsNumber(Streaming.Peak - Wanting), FText::AsNumber(Streaming.Peak))
				: FText::FromString(TEXT("Streaming textures and meshes"));
			DetailFrac = Wanting > 0 ? F : -1.f;
		}
		if ((bClear && Wanting == 0 && StepTime > 1.f) || StepTime > CatLoading::StreamingTimeoutSeconds)
		{
			Enter(EStep::Settle);
		}
		break;
	}
	case EStep::Settle:
	{
		UCatGraphicsSubsystem* G = GetGameInstance() ? GetGameInstance()->GetSubsystem<UCatGraphicsSubsystem>() : nullptr;
		bool bMeasuring = false;
		if (G && G->IsCalibrating())
		{
			// unclamped frame time: the stalls are what the measurement is after
			const ECatCalibration R = G->UpdateCalibration((float)FApp::GetDeltaTime(), bClear);
			if (R == ECatCalibration::Changed)
			{
				LumenTime = 0.f;  // new settings: the lighting settles again
				StepTime = 0.f;
			}
			else if (G->IsCalibrating() && StepTime > CatLoading::SettleTimeoutSeconds)
			{
				G->AbortCalibration();  // frames never got representative (endless compiles / streaming): keep this level
			}
			bMeasuring = G->IsCalibrating();
		}
		StepFrac = FMath::Min(1.f, LumenTime / CatLoading::LumenSettleSeconds);
		if (!bQueued)
		{
			DetailText = FText::FromString(bMeasuring ? G->GetCalibrationText()
				: FString::Printf(TEXT("Lumen global illumination converging (%.0f / %.0f s)"),
					FMath::Min(LumenTime, CatLoading::LumenSettleSeconds), CatLoading::LumenSettleSeconds));
			DetailFrac = StepFrac;
		}
		if (!bMeasuring && bClear && (LumenTime >= CatLoading::LumenSettleSeconds || StepTime > CatLoading::SettleTimeoutSeconds))
		{
			Enter(EStep::Fade);
		}
		break;
	}
	case EStep::Fade:
		DetailText = FText::GetEmpty();
		DetailFrac = -1.f;
		if (Overlay.IsValid())
		{
			Overlay->SetRenderOpacity(FMath::Clamp(1.f - StepTime / CatLoading::FadeSeconds, 0.f, 1.f));
		}
		if (StepTime >= CatLoading::FadeSeconds)
		{
			RemoveOverlay();
			Step = EStep::Done;
			bActive = false;
			UE_LOG(LogCatSim, Log, TEXT("Loading screen: done (%.0f s waiting on compile queues)"), QueueWaitTime);
			const uint32 Compiled = (GShaderCompilerStats ? GShaderCompilerStats->GetTotalShadersCompiled() : 0) - CompiledAtLaunch;
			UE_LOG(LogCatSim, Log, TEXT("Loading screen: waited on shader jobs %.0f s (peak %d, %u really compiled, the rest cache / DDC hits), ")
				TEXT("textures %.0f s (peak %d), meshes %.0f s (peak %d), GPU pipelines %.0f s (peak %d)"),
				Shaders.WaitSeconds, Shaders.MaxPeak, Compiled, Textures.WaitSeconds, Textures.MaxPeak,
				Meshes.WaitSeconds, Meshes.MaxPeak, Pipelines.WaitSeconds, Pipelines.MaxPeak);
			// What the "Compiling shaders x / y" counter really was: job queries vs. cache / DDC hits vs. real compiles
			// (the counter counts every submitted job, including those the shader cache answers at once).
			if (GShaderCompilingManager)
			{
				GShaderCompilingManager->PrintStats();
			}
		}
		break;
	default:
		break;
	}
}
