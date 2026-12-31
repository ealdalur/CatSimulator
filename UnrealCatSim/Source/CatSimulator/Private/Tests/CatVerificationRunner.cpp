#include "CatVerificationRunner.h"
#include "CatCharacter.h"
#include "CatAnimInstance.h"
#include "CatJumpComponent.h"
#include "CatPawSwipeComponent.h"
#include "CatCombatComponent.h"
#include "CatAIController.h"
#include "CatPlayerController.h"
#include "CatHUDWidget.h"
#include "CatWorldData.h"
#include "CatNavJumpLinkBuilder.h"
#include "CatGraphicsSubsystem.h"
#include "CatSelectionSubsystem.h"
#include "InteractableDoor.h"
#include "SwattableProp.h"
#include "EasterEggTrigger.h"
#include "LawnGrassManager.h"
#include "DynamicRHI.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "RoborockVacuum.h"
#include "Serialization/JsonReader.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "PhysicsEngine/BodySetup.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include <atomic>
#include "EngineUtils.h"
#include "InputKeyEventArgs.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "Engine/PostProcessVolume.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/UObjectIterator.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "DynamicRHI.h"
#include "RenderUtils.h"
#include "UnrealClient.h"
#include "ShaderCompiler.h"

DEFINE_LOG_CATEGORY_STATIC(LogCatVerify, Log, All);

namespace
{
	const FVector2D FootprintX(0.f, 1220.f);
	const FVector2D FootprintY(-1417.f, 0.f);

	int32 CVarInt(const TCHAR* Name)
	{
		IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name);
		return V ? V->GetInt() : INT32_MIN;
	}
	FString CVarStr(const TCHAR* Name)
	{
		IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name);
		return V ? V->GetString() : FString(TEXT("<missing>"));
	}
	void SetCVar(const TCHAR* Name, const FString& Value)
	{
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			V->Set(*Value, ECVF_SetByCode);
		}
	}

	struct FImgStats
	{
		static constexpr int32 GX = 16;
		static constexpr int32 GY = 12;
		double MeanLum = 0.0;
		double Grid[GX * GY] = {};
	};

	FImgStats ComputeStats(const FColor* Px, int32 W, int32 H)
	{
		FImgStats S;
		double Cnt[FImgStats::GX * FImgStats::GY] = {};
		double Sum = 0.0;
		for (int32 Y = 0; Y < H; ++Y)
		{
			const int32 CY = FMath::Min(Y * FImgStats::GY / H, FImgStats::GY - 1);
			for (int32 X = 0; X < W; ++X)
			{
				const FLinearColor L(Px[Y * W + X]); // sRGB -> linear
				const double Lum = 0.2126 * L.R + 0.7152 * L.G + 0.0722 * L.B;
				const int32 CX = FMath::Min(X * FImgStats::GX / W, FImgStats::GX - 1);
				S.Grid[CY * FImgStats::GX + CX] += Lum;
				Cnt[CY * FImgStats::GX + CX] += 1.0;
				Sum += Lum;
			}
		}
		S.MeanLum = Sum / FMath::Max(1, W * H);
		for (int32 I = 0; I < FImgStats::GX * FImgStats::GY; ++I)
		{
			S.Grid[I] = Cnt[I] > 0 ? S.Grid[I] / Cnt[I] : 0.0;
		}
		return S;
	}

	double Percentile(TArray<float> V, double P)
	{
		if (V.Num() == 0)
		{
			return 0.0;
		}
		V.Sort();
		const int32 I = FMath::Clamp(FMath::RoundToInt((V.Num() - 1) * P), 0, V.Num() - 1);
		return V[I];
	}
}

namespace
{
	// Uncooked -game runs compile missing shaders on demand; measuring or capturing while that queue
	// is draining records compile stalls / placeholder materials instead of the real frame.
	bool ShaderJobsPending()
	{
		return GShaderCompilingManager && GShaderCompilingManager->GetNumRemainingJobs() > 0;
	}
}

// Reads the path tracer's accumulated sample index of the rendered view (ULocalPlayer::ViewStates is private).
// The Cycles references are 1600x1200 (or -ResX/-ResY). If the window was resized or maximised, put it back,
// because a different aspect ratio changes the framing and invalidates the layout comparison.
// Returns true once the viewport has the capture size.
static bool EnsureCaptureViewportSize()
{
	int32 W = 1600, H = 1200;
	FParse::Value(FCommandLine::Get(), TEXT("ResX="), W);
	FParse::Value(FCommandLine::Get(), TEXT("ResY="), H);
	FViewport* VP = GEngine && GEngine->GameViewport ? GEngine->GameViewport->Viewport : nullptr;
	if (!VP || VP->GetSizeXY() == FIntPoint(W, H))
	{
		return true;
	}
	static double LastRequest = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (Now - LastRequest > 1.0)
	{
		LastRequest = Now;
		UE_LOG(LogCatVerify, Display, TEXT("  viewport is %dx%d, restoring %dx%d for the capture"), VP->GetSizeXY().X, VP->GetSizeXY().Y, W, H);
		FSystemResolution::RequestResolutionChange(W, H, EWindowMode::Windowed);
	}
	return false;
}

class FCatPathTracerProbe : public FSceneViewExtensionBase
{
public:
	FCatPathTracerProbe(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister) {}
	virtual void PostRenderView_RenderThread(FRDGBuilder& GraphBuilder, FSceneView& InView) override
	{
		if (InView.State)
		{
			Samples.store((int32)InView.State->GetPathTracingSampleIndex());
			Target.store((int32)InView.State->GetPathTracingSampleCount());
		}
	}
	std::atomic<int32> Samples{ -1 };
	std::atomic<int32> Target{ 0 };
};

int32 ACatVerificationRunner::PathTracerSamples(int32* OutTarget) const
{
	const FCatPathTracerProbe* Probe = static_cast<const FCatPathTracerProbe*>(PTProbe.Get());
	if (!Probe)
	{
		return -1;
	}
	if (OutTarget)
	{
		*OutTarget = Probe->Target.load();
	}
	return Probe->Samples.load();
}

ACatVerificationRunner::ACatVerificationRunner()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
}

void ACatVerificationRunner::BeginPlay()
{
	Super::BeginPlay();
	FParse::Value(FCommandLine::Get(), TEXT("CatCaptureSPP="), CaptureSPP);
	CaptureSPP = FMath::Clamp(CaptureSPP, 4, 4096);
	const bool bGfxAudit = FParse::Param(FCommandLine::Get(), TEXT("CatGfxAudit"));
	OutDir = FPaths::ConvertRelativePathToFull(bGfxAudit ? FPaths::ProjectDir() / TEXT("GraphicsAudit/Game") : FPaths::ProjectSavedDir() / TEXT("VerificationRenders"));
	// -CatGfxOut=<dir> / -CatGfxScenes=<file>: a diagnostic shot list captured outside the audit's Game folder
	FString OutOverride;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatGfxOut="), OutOverride))
	{
		OutDir = FPaths::ConvertRelativePathToFull(OutOverride);
	}
	IFileManager::Get().MakeDirectory(*OutDir, true);
	Metrics = MakeShared<FJsonObject>();
	PTProbe = FSceneViewExtensions::NewExtension<FCatPathTracerProbe>();
	if (bGfxAudit)
	{
		BuildGraphicsAuditSteps();
	}
	else
	{
		BuildSteps();
	}
	UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY start: %d steps, output %s"), Steps.Num(), *OutDir);
}

// ---------------------------------------------------------------------------------------------
// Helpers

APlayerController* ACatVerificationRunner::PC() const
{
	return GetWorld()->GetFirstPlayerController();
}

ACatCharacter* ACatVerificationRunner::PlayerCat() const
{
	APlayerController* P = PC();
	return P ? Cast<ACatCharacter>(P->GetPawn()) : nullptr;
}

TArray<ACatCharacter*> ACatVerificationRunner::AllCats() const
{
	TArray<ACatCharacter*> Out;
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		Out.Add(*It);
	}
	Out.Sort([](const ACatCharacter& A, const ACatCharacter& B) { return (uint8)A.CatId < (uint8)B.CatId; });
	return Out;
}

ACatCharacter* ACatVerificationRunner::CatById(uint8 Id) const
{
	for (ACatCharacter* C : AllCats())
	{
		if ((uint8)C->CatId == Id)
		{
			return C;
		}
	}
	return nullptr;
}

FVector ACatVerificationRunner::Feet(const ACatCharacter* Cat) const
{
	return Cat->GetActorLocation() - FVector(0, 0, Cat->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

void ACatVerificationRunner::Teleport(ACatCharacter* Cat, const FVector& FeetLoc, float Yaw) const
{
	const float HH = Cat->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	Cat->SetActorLocationAndRotation(FeetLoc + FVector(0, 0, HH + 1.5f), FRotator(0.f, Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
	if (UCharacterMovementComponent* M = Cat->GetCharacterMovement())
	{
		M->StopMovementImmediately();
		M->SetMovementMode(MOVE_Falling);
	}
	if (AController* C = Cat->GetController())
	{
		C->SetControlRotation(FRotator(-12.f, Yaw, 0.f));
	}
}

bool ACatVerificationRunner::TraceFloor(const FVector& From, float Depth, FVector& OutHit, FVector& OutNormal, const AActor* IgnoreExtra) const
{
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyFloor), true);
	for (ACatCharacter* C : AllCats())
	{
		Q.AddIgnoredActor(C);
	}
	if (IgnoreExtra)
	{
		Q.AddIgnoredActor(IgnoreExtra);
	}
	FHitResult H;
	if (GetWorld()->LineTraceSingleByChannel(H, From, From - FVector(0, 0, Depth), ECC_Pawn, Q))
	{
		OutHit = H.ImpactPoint;
		OutNormal = H.ImpactNormal;
		return true;
	}
	return false;
}

bool ACatVerificationRunner::CapsuleFree(const FVector& Center, float Radius, float HalfHeight) const
{
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyFit), false);
	for (ACatCharacter* C : AllCats())
	{
		Q.AddIgnoredActor(C);
	}
	return !GetWorld()->OverlapBlockingTestByChannel(Center, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(Radius, HalfHeight), Q);
}

FString ACatVerificationRunner::DescribeSpot(const FVector& From, float Depth, const AActor* IgnoreExtra) const
{
	FVector Hit, N;
	if (!TraceFloor(From, Depth, Hit, N, IgnoreExtra))
	{
		return FString::Printf(TEXT("no hit below %s within %.0f"), *From.ToCompactString(), Depth);
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyFitWhy), false);
	for (ACatCharacter* C : AllCats())
	{
		Q.AddIgnoredActor(C);
	}
	TArray<FOverlapResult> Over;
	GetWorld()->OverlapMultiByChannel(Over, Hit + FVector(0, 0, 15.f), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(10.f, 13.f), Q);
	FString Blockers;
	for (const FOverlapResult& O : Over)
	{
		if (O.bBlockingHit)
		{
			Blockers += FString::Printf(TEXT(" %s/%s"), O.GetActor() ? *O.GetActor()->GetActorNameOrLabel() : TEXT("?"),
				O.GetComponent() ? *O.GetComponent()->GetName() : TEXT("?"));
		}
	}
	return FString::Printf(TEXT("hit z=%.1f n.z=%.2f blockers:%s"), Hit.Z, N.Z, Blockers.IsEmpty() ? TEXT(" none") : *Blockers);
}

void ACatVerificationRunner::ResetCat(ACatCharacter* Cat) const
{
	if (!Cat)
	{
		return;
	}
	if (Cat->CombatComp && Cat->CombatComp->IsInFight())
	{
		Cat->CombatComp->EndFight(false);
	}
	if (Cat->IsDancing())
	{
		Cat->StopDance();
	}
	if (Cat->bIsCrouched)
	{
		Cat->SetCrouchHeld(false);
		Cat->UnCrouch();
	}
	Cat->SetMovementLocked(false);
	Cat->ReturnToLocomotion(0.1f);
}

void ACatVerificationRunner::ShowHUD(bool bShow) const
{
	if (ACatPlayerController* P = Cast<ACatPlayerController>(PC()))
	{
		if (UCatHUDWidget* H = P->GetHUDWidget())
		{
			H->SetVisibility(bShow ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
		}
	}
}

// Unpaused Lumen convergence time before an audit capture (variant command "cat.gfx.settle <s>"). With 16-frame
// radiosity accumulation the surface cache needs ~25 s after a teleport (Cam_19: -0.67 EV at 4 s, +0.03 at 32 s).
static float& GfxLumenSettleSeconds()
{
	static float Seconds = 24.f;
	return Seconds;
}

// Motion capture (variant command "cat.gfx.orbit <deg/s> [s] [cat]"): after the settle the shot camera turns in place
// (or with "cat", circles the cat nearest its view axis) for [s] seconds (default 0.4) and the frame is captured mid-swing, unpaused - the temporal
// filters' (TSR, Lumen) ghosting in a fast camera pan, which a paused still capture never shows. 0 = still captures.
static FVector3f& GfxOrbit()
{
	static FVector3f RateSecondsPivot(0.f, 0.4f, 0.f); // Z: 0 = turn in place, 1 = circle the cat nearest the view axis
	return RateSecondsPivot;
}

static void OrbitCamera(ACameraActor* Cam, const FVector& Pos, const FVector& Fwd, const FVector& Up, const FVector& Pivot, float Deg)
{
	const FQuat Q(FVector::UpVector, FMath::DegreesToRadians(Deg));
	Cam->SetActorLocationAndRotation(Pivot + Q.RotateVector(Pos - Pivot),
		FRotationMatrix::MakeFromXZ(Q.RotateVector(Fwd), Q.RotateVector(Up)).Rotator());
}

float ACatVerificationRunner::SunLux() const
{
	// The authored intensity, captured once: the exposure calibration must not follow "cat.light.sun 0" (sky-only
	// diagnostics would otherwise be exposed for a sunless scene).
	static float Authored = -1.f;
	if (Authored > 0.f)
	{
		return Authored;
	}
	for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
	{
		if (UDirectionalLightComponent* L = Cast<UDirectionalLightComponent>(It->GetLightComponent()))
		{
			if (L->Intensity > 0.f)
			{
				Authored = L->Intensity;
				return Authored;
			}
		}
	}
	return 80000.f;
}

ACameraActor* ACatVerificationRunner::ViewFromCamera(const FString& Prefix)
{
	const UCatWorldData* D = UCatWorldData::Get(this);
	const FCatCameraShot* Shot = D ? D->FindCamera(Prefix) : nullptr;
	return Shot ? ViewFromShot(*Shot) : nullptr;
}

ACameraActor* ACatVerificationRunner::ViewFromShot(const FCatCameraShot& ShotRef)
{
	const UCatWorldData* D = UCatWorldData::Get(this);
	if (!D)
	{
		return nullptr;
	}
	const FCatCameraShot* Shot = &ShotRef;
	if (!ShotCamera)
	{
		ShotCamera = GetWorld()->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity);
	}
	const FRotator Rot = FRotationMatrix::MakeFromXZ(Shot->Forward, Shot->Up).Rotator();
	ShotCamera->SetActorLocationAndRotation(Shot->Position, Rot);
	UCameraComponent* Cam = ShotCamera->GetCameraComponent();
	Cam->SetFieldOfView(Shot->HFovDeg);
	Cam->SetConstraintAspectRatio(true);
	Cam->SetAspectRatio((float)Shot->Aspect.X / (float)FMath::Max(1, Shot->Aspect.Y));
	// Calibrated exposure: UE pixel = k*L / (1.2 * 2^EV100) must equal Cycles pixel = L * 2^ev,
	// with k = sun lux / Blender sun strength  =>  EV100 = log2(k / 1.2) - ev.
	const float K = SunLux() / FMath::Max(1.f, D->SunStrengthBlender);
	const float EV100 = FMath::Log2(K / 1.2f) - Shot->EvExposure;
	FPostProcessSettings& PP = Cam->PostProcessSettings;
	PP.bOverride_AutoExposureMethod = true;
	PP.AutoExposureMethod = AEM_Histogram;
	PP.bOverride_AutoExposureMinBrightness = true;
	PP.bOverride_AutoExposureMaxBrightness = true;
	PP.AutoExposureMinBrightness = EV100;
	PP.AutoExposureMaxBrightness = EV100;
	PP.bOverride_AutoExposureBias = true;
	PP.AutoExposureBias = 0.f;
	PP.bOverride_DepthOfFieldFstop = true;
	PP.DepthOfFieldFstop = 32.f;
	Cam->PostProcessBlendWeight = 1.f;
	if (APlayerController* P = PC())
	{
		P->SetViewTarget(ShotCamera);
		if (P->PlayerCameraManager)
		{
			P->PlayerCameraManager->UpdateCamera(0.f);
		}
	}
	Metrics->SetNumberField(FString::Printf(TEXT("ev100_%s"), *Shot->Name.ToString()), EV100);
	return ShotCamera;
}

void ACatVerificationRunner::HandleScreenshot(int32 Width, int32 Height, const TArray<FColor>& Colors)
{
	if (!bShotRequested)
	{
		return;
	}
	ShotPixels = Colors;
	ShotSize = FIntPoint(Width, Height);
	bShotReceived = true;
}

void ACatVerificationRunner::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (ShotHandle.IsValid())
	{
		UGameViewportClient::OnScreenshotCaptured().Remove(ShotHandle);
		ShotHandle.Reset();
	}
	Super::EndPlay(EndPlayReason);
}

int32 ACatVerificationRunner::PollCapture(const FString& FileName, TArray<FColor>& OutPixels, FIntPoint& OutSize, bool bShowUI)
{
	if (!bShotRequested)
	{
		if (!ShotHandle.IsValid())
		{
			ShotHandle = UGameViewportClient::OnScreenshotCaptured().AddUObject(this, &ACatVerificationRunner::HandleScreenshot);
		}
		bShotRequested = true;
		bShotReceived = false;
		ShotPixels.Reset();
		ShotRequestTime = FPlatformTime::Seconds();
		if (APlayerController* P = PC(); P && P->PlayerCameraManager)
		{
			const AActor* VT = P->PlayerCameraManager->GetViewTarget();
			UE_LOG(LogCatVerify, Display, TEXT("Capture %s: view target %s, camera %s rot %s fov %.1f"), *FileName,
				VT ? *VT->GetActorNameOrLabel() : TEXT("none"), *P->PlayerCameraManager->GetCameraLocation().ToString(),
				*P->PlayerCameraManager->GetCameraRotation().ToString(), P->PlayerCameraManager->GetFOVAngle());
		}
		FScreenshotRequest::RequestScreenshot(FileName, bShowUI, /*bAddFilenameSuffix*/ false);
		return 0;
	}
	if (!bShotReceived)
	{
		if (FPlatformTime::Seconds() - ShotRequestTime < 10.0)
		{
			return 0;
		}
		bShotRequested = false;
		UE_LOG(LogCatVerify, Warning, TEXT("Capture %s: no screenshot delivered within 10 s"), *FileName);
		return -1;
	}
	bShotRequested = false;
	bShotReceived = false;
	OutPixels = MoveTemp(ShotPixels);
	OutSize = ShotSize;
	if (OutSize.X <= 0 || OutSize.Y <= 0 || OutPixels.Num() != OutSize.X * OutSize.Y)
	{
		return -1;
	}
	double Sum = 0.0;
	int32 NonBlack = 0;
	for (FColor& C : OutPixels)
	{
		C.A = 255;
		Sum += C.R + C.G + C.B;
		NonBlack += (C.R | C.G | C.B) != 0 ? 1 : 0;
	}
	UE_LOG(LogCatVerify, Display, TEXT("Capture %s: mean sRGB %.2f, non-black pixels %d / %d"), *FileName,
		Sum / FMath::Max(1, OutPixels.Num() * 3), NonBlack, OutPixels.Num());
	const FImageView View(OutPixels.GetData(), OutSize.X, OutSize.Y, EGammaSpace::sRGB);
	const FString Path = OutDir / FileName;
	const bool bOk = FImageUtils::SaveImageByExtension(*Path, View);
	UE_LOG(LogCatVerify, Display, TEXT("Capture %s (%dx%d) -> %s"), *FileName, OutSize.X, OutSize.Y, bOk ? TEXT("saved") : TEXT("FAILED"));
	return bOk ? 1 : -1;
}

void ACatVerificationRunner::CompareWithReference(const FString& CamName, const FString& Label, const TArray<FColor>& Px, const FIntPoint& Size, bool bInterior)
{
	const FString RefPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("GraphicsAudit/Reference") / (CamName + TEXT(".png")));
	FImage Ref;
	if (!FImageUtils::LoadImage(*RefPath, Ref))
	{
		Record(1, FString::Printf(TEXT("compare_%s_%s"), *Label, *CamName), false, FString::Printf(TEXT("reference missing: %s"), *RefPath));
		return;
	}
	Ref.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
	const FImgStats A = ComputeStats(Px.GetData(), Size.X, Size.Y);
	const FImgStats B = ComputeStats(Ref.AsBGRA8().GetData(), Ref.SizeX, Ref.SizeY);

	// Exposure ratio (in EV) and structural agreement of the log-luminance layout.
	const double EvDelta = FMath::Log2(FMath::Max(A.MeanLum, 1e-6) / FMath::Max(B.MeanLum, 1e-6));
	constexpr int32 N = FImgStats::GX * FImgStats::GY;
	double LA[N], LB[N], MA = 0, MB = 0;
	for (int32 I = 0; I < N; ++I)
	{
		LA[I] = FMath::Log2(A.Grid[I] + 1e-4);
		LB[I] = FMath::Log2(B.Grid[I] + 1e-4);
		MA += LA[I];
		MB += LB[I];
	}
	MA /= N;
	MB /= N;
	double Cov = 0, VA = 0, VB = 0, Rms = 0;
	for (int32 I = 0; I < N; ++I)
	{
		Cov += (LA[I] - MA) * (LB[I] - MB);
		VA += FMath::Square(LA[I] - MA);
		VB += FMath::Square(LB[I] - MB);
		Rms += FMath::Square((LA[I] - MA) - (LB[I] - MB));
	}
	const double Corr = Cov / FMath::Max(1e-9, FMath::Sqrt(VA * VB));
	Rms = FMath::Sqrt(Rms / N);

	TSharedPtr<FJsonObject> X = MakeShared<FJsonObject>();
	X->SetNumberField(TEXT("ue_mean_lum"), A.MeanLum);
	X->SetNumberField(TEXT("ref_mean_lum"), B.MeanLum);
	X->SetNumberField(TEXT("ev_delta"), EvDelta);
	X->SetNumberField(TEXT("log_grid_correlation"), Corr);
	X->SetNumberField(TEXT("log_grid_rms_ev"), Rms);
	const bool bPass = FMath::Abs(EvDelta) <= 1.0 && Corr >= 0.6;
	Record(1, FString::Printf(TEXT("compare_%s_%s"), *Label, *CamName), bPass,
		FString::Printf(TEXT("%s: mean lum UE %.4f vs Cycles %.4f (%.2f EV), layout corr %.3f, rms %.2f EV"),
			bInterior ? TEXT("interior") : TEXT("exterior"), A.MeanLum, B.MeanLum, EvDelta, Corr, Rms), X);
}

void ACatVerificationRunner::Record(int32 Gate, const FString& Check, bool bPass, const FString& Detail, TSharedPtr<FJsonObject> Extra)
{
	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetNumberField(TEXT("gate"), Gate);
	R->SetStringField(TEXT("check"), Check);
	R->SetBoolField(TEXT("pass"), bPass);
	R->SetStringField(TEXT("detail"), Detail);
	if (Extra.IsValid())
	{
		R->SetObjectField(TEXT("data"), Extra);
	}
	Results.Add(R);
	UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY [%s] gate %d %s: %s"), bPass ? TEXT("PASS") : TEXT("FAIL"), Gate, *Check, *Detail);
}

void ACatVerificationRunner::AddStep(const FString& Name, float Timeout, TFunction<void()> Begin, TFunction<bool(float)> Update)
{
	// -CatVerifySteps=gate4_doors,capture_PT  runs only matching steps (prefix match); the selection
	// steps, the gameplay snapshot and the final restore always run because later steps depend on them.
	FString Filter;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatVerifySteps="), Filter, false) && !Filter.IsEmpty())
	{
		const bool bAlways = Name.StartsWith(TEXT("wait_")) || Name.StartsWith(TEXT("gate2_")) ||
			Name.StartsWith(TEXT("snapshot_")) || Name == TEXT("restore");
		TArray<FString> Prefixes;
		Filter.ParseIntoArray(Prefixes, TEXT(","), true);
		bool bMatch = bAlways;
		for (const FString& P : Prefixes)
		{
			bMatch |= Name.StartsWith(P.TrimStartAndEnd());
		}
		if (!bMatch)
		{
			return;
		}
	}
	FStep S;
	S.Name = Name;
	S.Timeout = Timeout;
	S.Begin = MoveTemp(Begin);
	S.Update = MoveTemp(Update);
	Steps.Add(MoveTemp(S));
}

// ---------------------------------------------------------------------------------------------
// Tick / sequencing

void ACatVerificationRunner::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// The player camera manager is not updated while the game is paused; captures pause the game and
	// switch view targets, so keep the POV current or the frame shows the previous camera.
	if (GetWorld()->IsPaused())
	{
		// Only until the POV has reached the view target: refreshing a settled camera every frame would
		// restart path-tracer accumulation.
		if (APlayerController* P = PC(); P && P->PlayerCameraManager)
		{
			const AActor* VT = P->PlayerCameraManager->GetViewTarget();
			if (VT && (!P->PlayerCameraManager->GetCameraLocation().Equals(VT->GetActorLocation(), 0.5) ||
				!P->PlayerCameraManager->GetCameraRotation().Equals(VT->GetActorRotation(), 0.05f)) && VT->IsA<ACameraActor>())
			{
				P->PlayerCameraManager->UpdateCamera(0.f);
				++CameraRefreshes;
			}
		}
	}
	if (bMeasuring)
	{
		FrameTimes.Add((float)FApp::GetDeltaTime() * 1000.f);
	}
	for (FPropTrack& T : Props)
	{
		ASwattableProp* P = T.Prop.Get();
		if (!P || T.bTunnel)
		{
			continue;
		}
		// Track the centre of mass: it is always inside the collision hull, whereas the pivot of a resting prop can sit
		// exactly on (or a hair below) the surface it stands on and make a tiny nudge look like a crossing.
		const FVector Now = P->Mesh->GetCenterOfMass();
		T.PeakSpeed = FMath::Max(T.PeakSpeed, (float)P->Mesh->GetPhysicsLinearVelocity().Size());
		const FVector Step = Now - T.Last;
		// A body can only pass through a surface within one step if it moves farther than its own half-size along
		// the motion (otherwise the contact solver resolves it). Below that, a centre-of-mass segment that touches
		// the surface the prop rests on, or a static mesh it overlaps at rest, is not tunnelling.
		const FVector E = P->Mesh->Bounds.BoxExtent;
		const FVector D = Step.GetSafeNormal();
		const double Support = FMath::Abs(D.X) * E.X + FMath::Abs(D.Y) * E.Y + FMath::Abs(D.Z) * E.Z;
		if (Step.SizeSquared() > 0.25f && Step.Size() > Support)
		{
			// Any static surface crossed between consecutive frames means the body tunnelled.
			FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyTunnel), true, P);
			for (ACatCharacter* C : AllCats())
			{
				Q.AddIgnoredActor(C);
			}
			FHitResult H;
			if (GetWorld()->LineTraceSingleByObjectType(H, T.Last, Now, FCollisionObjectQueryParams(ECC_WorldStatic), Q))
			{
				T.bTunnel = true;
				T.TunnelInfo = FString::Printf(TEXT("crossed %s between %s and %s"), *GetNameSafe(H.GetActor()), *T.Last.ToCompactString(), *Now.ToCompactString());
			}
		}
		T.Last = Now; // per-frame segments, so curved paths aren't approximated by long chords
	}

	if (bDone)
	{
		return;
	}
	if (StepIndex < 0 || StepIndex >= Steps.Num())
	{
		StepIndex = 0;
		StepStart = FPlatformTime::Seconds();
		UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY step: %s"), *Steps[0].Name);
		if (Steps[0].Begin)
		{
			Steps[0].Begin();
		}
		return;
	}
	FStep& S = Steps[StepIndex];
	const float T = (float)(FPlatformTime::Seconds() - StepStart);
	bool bFinished = S.Update ? S.Update(T) : true;
	if (!bFinished && T > S.Timeout)
	{
		Record(0, S.Name, false, FString::Printf(TEXT("step timed out after %.1f s"), S.Timeout));
		bFinished = true;
	}
	if (bFinished)
	{
		++StepIndex;
		if (StepIndex >= Steps.Num())
		{
			Finish();
			return;
		}
		StepStart = FPlatformTime::Seconds();
		UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY step: %s"), *Steps[StepIndex].Name);
		if (Steps[StepIndex].Begin)
		{
			Steps[StepIndex].Begin();
		}
	}
}

void ACatVerificationRunner::Finish()
{
	bDone = true;
	int32 Pass = 0, Fail = 0;
	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const TSharedPtr<FJsonObject>& R : Results)
	{
		(R->GetBoolField(TEXT("pass")) ? Pass : Fail)++;
		Arr.Add(MakeShared<FJsonValueObject>(R));
	}
	TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("map"), GetWorld()->GetMapName());
	Root->SetStringField(TEXT("rhi"), GDynamicRHI ? GDynamicRHI->GetName() : TEXT("none"));
	Root->SetStringField(TEXT("adapter"), GRHIAdapterName);
	Root->SetNumberField(TEXT("passed"), Pass);
	Root->SetNumberField(TEXT("failed"), Fail);
	Root->SetArrayField(TEXT("results"), Arr);
	Root->SetObjectField(TEXT("metrics"), Metrics);
	FString Json;
	TSharedRef<TJsonWriter<>> W = TJsonWriterFactory<>::Create(&Json);
	FJsonSerializer::Serialize(Root.ToSharedRef(), W);
	FFileHelper::SaveStringToFile(Json, *(OutDir / TEXT("verification_report.json")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY done: %d passed, %d failed -> %s"), Pass, Fail, *(OutDir / TEXT("verification_report.json")));
	ShowHUD(true);
	if (FParse::Param(FCommandLine::Get(), TEXT("CatVerifyQuit")))
	{
		if (APlayerController* P = PC())
		{
			P->ConsoleCommand(TEXT("quit"));
		}
		else
		{
			FPlatformMisc::RequestExit(false);
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Gates

void ACatVerificationRunner::BuildSteps()
{
	// ---- Gate 2: selection screen -------------------------------------------------------------
	AddStep(TEXT("wait_selection"), 20.f, nullptr, [this](float T)
	{
		UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this);
		return Sel && Sel->IsActive() && Sel->NumCats() == 3 && T > 2.5f;
	});

	AddStep(TEXT("gate2_lineup"), 5.f, [this]()
	{
		UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this);
		const TArray<ACatCharacter*> Cats = AllCats();
		Record(2, TEXT("three_cats_present"), Cats.Num() == 3, FString::Printf(TEXT("%d cats in world"), Cats.Num()));
		const int32 Focus = Sel ? Sel->GetFocusIndex() : -1;
		for (int32 I = 0; Sel && I < Sel->NumCats(); ++I)
		{
			ACatCharacter* C = Sel->GetCat(I);
			if (!C)
			{
				continue;
			}
			const FVector L = C->GetActorLocation();
			const bool bInside = L.X >= FootprintX.X && L.X <= FootprintX.Y && L.Y >= FootprintY.X && L.Y <= FootprintY.Y;
			Record(2, FString::Printf(TEXT("inside_footprint_%s"), CatClips::CatName(C->CatId)), bInside, L.ToCompactString());
			const UCatAnimInstance* A = C->GetCatAnim();
			if (I == Focus)
			{
				Record(2, FString::Printf(TEXT("focused_dances_%s"), CatClips::CatName(C->CatId)), C->IsDancing(),
					FString::Printf(TEXT("focus %d dancing=%d"), I, C->IsDancing()));
			}
			else
			{
				const bool bSit = A && A->GetBaseClip() == ECatClip::Idle_Sit && !C->IsDancing();
				Record(2, FString::Printf(TEXT("idle_sit_%s"), CatClips::CatName(C->CatId)), bSit,
					FString::Printf(TEXT("base clip %s"), A ? CatClips::Name(A->GetBaseClip()) : TEXT("<no anim>")));
			}
		}
		if (Sel)
		{
			Sel->SetFocus(0);
		}
	}, [](float T) { return T > 0.6f; });

	for (int32 FocusIdx : { 0, 2 })
	{
		AddStep(FString::Printf(TEXT("gate2_focus_%d"), FocusIdx), 5.f, [this, FocusIdx]()
		{
			UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this);
			if (Sel && FocusIdx == 2)
			{
				Sel->SetFocus(2);
			}
		}, [this, FocusIdx](float T)
		{
			if (T < 0.6f)
			{
				return false;
			}
			UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this);
			int32 NumDancing = 0;
			bool bFocusedDancing = false;
			for (int32 I = 0; Sel && I < Sel->NumCats(); ++I)
			{
				if (ACatCharacter* C = Sel->GetCat(I))
				{
					NumDancing += C->IsDancing() ? 1 : 0;
					bFocusedDancing |= (I == FocusIdx && C->IsDancing());
				}
			}
			Record(2, FString::Printf(TEXT("only_focused_dances_%d"), FocusIdx), bFocusedDancing && NumDancing == 1,
				FString::Printf(TEXT("focused dancing=%d, total dancing=%d"), bFocusedDancing, NumDancing));
			return true;
		});
	}

	AddStep(TEXT("gate2_confirm"), 6.f, [this]()
	{
		if (UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this))
		{
			Sel->Confirm(PC(), 0);
		}
	}, [this](float T)
	{
		if (T < 1.5f)
		{
			return false;
		}
		ACatCharacter* P = PlayerCat();
		int32 NumAI = 0;
		for (ACatCharacter* C : AllCats())
		{
			if (ACatAIController* AI = Cast<ACatAIController>(C->GetController()))
			{
				++NumAI;
				AI->bHoldForScript = true;
			}
		}
		Record(2, TEXT("confirm_one_player_two_ai"), P && P->CatId == ECatId::Cheezit && NumAI == 2,
			FString::Printf(TEXT("player=%s, AI cats=%d"), P ? CatClips::CatName(P->CatId) : TEXT("none"), NumAI));
		return true;
	});

	// ---- Gate 1: rendering configuration ------------------------------------------------------
	// Collision diagnostics: what do downward traces at known floor points actually hit?
	AddStep(TEXT("snapshot_collision_diag"), 5.f, [this]()
	{
		int32 Logged = 0;
		for (TActorIterator<AStaticMeshActor> It(GetWorld()); It && Logged < 3; ++It)
		{
			UStaticMeshComponent* C = It->GetStaticMeshComponent();
			UStaticMesh* SM = C ? C->GetStaticMesh() : nullptr;
			if (!SM || !SM->GetName().StartsWith(TEXT("HS_")))
			{
				continue;
			}
			const UBodySetup* BS = SM->GetBodySetup();
			UE_LOG(LogCatVerify, Display, TEXT("DIAG body %s mesh=%s enabled=%d pawn=%d vis=%d bodyValid=%d trimeshes=%d ctf=%d dbl=%d mobility=%d"),
				*It->GetActorNameOrLabel(), *SM->GetName(), (int32)C->GetCollisionEnabled(),
				(int32)C->GetCollisionResponseToChannel(ECC_Pawn), (int32)C->GetCollisionResponseToChannel(ECC_Visibility),
				C->GetBodyInstance() && C->GetBodyInstance()->IsValidBodyInstance() ? 1 : 0,
				BS ? BS->TriMeshGeometries.Num() : -1, BS ? (int32)BS->CollisionTraceFlag : -1,
				BS && BS->bDoubleSidedGeometry ? 1 : 0, (int32)C->Mobility);
			++Logged;
		}
		const FVector2D Pts[] = { {900, -820}, {600, -700}, {300, -1000}, {88, -1078}, {1000, -300}, {600, 300} };
		for (const FVector2D& P : Pts)
		{
			for (ECollisionChannel Ch : { ECC_Pawn, ECC_Visibility, ECC_WorldStatic })
			{
				FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyDiag), true);
				TArray<FHitResult> Hits;
				GetWorld()->LineTraceMultiByChannel(Hits, FVector(P.X, P.Y, 700.f), FVector(P.X, P.Y, -400.f), Ch, Q);
				FString Desc;
				for (const FHitResult& H : Hits)
				{
					Desc += FString::Printf(TEXT(" [%s z=%.1f n=(%.2f,%.2f,%.2f)%s]"), H.GetActor() ? *H.GetActor()->GetActorNameOrLabel() : TEXT("?"),
						H.ImpactPoint.Z, H.ImpactNormal.X, H.ImpactNormal.Y, H.ImpactNormal.Z, H.bBlockingHit ? TEXT(" block") : TEXT(""));
				}
				FHitResult Obj;
				const bool bObj = GetWorld()->LineTraceSingleByObjectType(Obj, FVector(P.X, P.Y, 700.f), FVector(P.X, P.Y, -400.f),
					FCollisionObjectQueryParams(ECC_WorldStatic), Q);
				UE_LOG(LogCatVerify, Display, TEXT("DIAG trace (%.0f,%.0f) ch=%d hits=%d%s | objWorldStatic=%s"), P.X, P.Y, (int32)Ch, Hits.Num(), *Desc,
					bObj ? *FString::Printf(TEXT("%s z=%.1f"), Obj.GetActor() ? *Obj.GetActor()->GetActorNameOrLabel() : TEXT("?"), Obj.ImpactPoint.Z) : TEXT("none"));
			}
		}
	}, nullptr);

	// Plain gameplay frame (player camera, auto exposure) as a sanity reference for the calibrated captures.
	AddStep(TEXT("snapshot_gameplay"), 10.f, nullptr, [this](float T)
	{
		if (T < 3.0f)
		{
			return false;
		}
		TArray<FColor> Px;
		FIntPoint Size;
		return PollCapture(TEXT("UE_Gameplay_View.png"), Px, Size) != 0;
	});

	AddStep(TEXT("gate1_config"), 5.f, [this]()
	{
		Record(1, TEXT("allow_static_lighting_0"), CVarInt(TEXT("r.AllowStaticLighting")) == 0,
			FString::Printf(TEXT("r.AllowStaticLighting=%d"), CVarInt(TEXT("r.AllowStaticLighting"))));
		const FString Rhi = GDynamicRHI ? GDynamicRHI->GetName() : TEXT("none");
		Record(1, TEXT("rhi_dx12"), Rhi.Contains(TEXT("D3D12")), Rhi);
		Record(1, TEXT("hardware_ray_tracing"), IsRayTracingEnabled(), FString::Printf(TEXT("IsRayTracingEnabled=%d adapter=%s"), IsRayTracingEnabled(), *GRHIAdapterName));
		Record(1, TEXT("tsr"), CVarInt(TEXT("r.AntiAliasingMethod")) == 4, FString::Printf(TEXT("r.AntiAliasingMethod=%d"), CVarInt(TEXT("r.AntiAliasingMethod"))));
		const FString Den = CVarStr(TEXT("r.PathTracing.Denoiser.Name"));
		const bool bNne = FModuleManager::Get().IsModuleLoaded(TEXT("NNEDenoiser"));
		Record(1, TEXT("nne_denoiser"), Den == TEXT("NNEDenoiser") && bNne, FString::Printf(TEXT("denoiser=%s module loaded=%d"), *Den, bNne));
		Record(1, TEXT("lumen_hwrt"), CVarInt(TEXT("r.Lumen.HardwareRayTracing")) == 1,
			FString::Printf(TEXT("r.Lumen.HardwareRayTracing=%d LightingMode=%d"), CVarInt(TEXT("r.Lumen.HardwareRayTracing")), CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode"))));
	}, [](float) { return true; });

	// ---- Graphics levels and the frame-rate counter --------------------------------------------
	// Medium, then Low, then back to High: each level's key settings and the Low grass; High must come back exactly.
	// Then the HUD counter against the engine's frame counter over 2 s.
	{
		struct FQualityCheck { int32 Phase = 0; uint64 Frames0 = 0; double T0 = 0.0; FString HighSP, HighMip, HighFps; };
		TSharedRef<FQualityCheck> QC = MakeShared<FQualityCheck>();
		AddStep(TEXT("gate1_quality_levels"), 30.f, [this, QC]()
		{
			QC->Phase = 0;
			QC->HighSP = CVarStr(TEXT("r.ScreenPercentage"));
			QC->HighMip = CVarStr(TEXT("r.Streaming.MipBias"));
			QC->HighFps = CVarStr(TEXT("t.MaxFPS"));
		}, [this, QC](float T)
		{
			UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this);
			if (!G)
			{
				Record(1, TEXT("quality_levels"), false, TEXT("no graphics subsystem"));
				return true;
			}
			auto Grass = [this](bool& bShadow, bool& bRT)
			{
				bShadow = bRT = false;
				for (TActorIterator<ALawnGrassManager> It(GetWorld()); It; ++It)
				{
					for (const UHierarchicalInstancedStaticMeshComponent* H : It->PatchComponents)
					{
						bShadow |= H && H->CastShadow;
						bRT |= H && H->bVisibleInRayTracing;
					}
				}
			};
			bool bShadow = false, bRT = false;
			if (QC->Phase == 0)
			{
				Record(1, TEXT("quality_starts_high"), G->GetQuality() == ECatQuality::High && CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode")) == 1,
					FString::Printf(TEXT("%s; %s"), *G->GetQualitySettingLabel(), *G->GetHardwareSummary()));
				G->SetQualitySetting(false, ECatQuality::Medium);
				QC->Phase = 1;
			}
			else if (QC->Phase == 1 && T > 2.f)
			{
				const bool bOk = CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode")) == 1 && CVarInt(TEXT("r.RayTracedTranslucency.Allowed")) == 0
					&& CVarInt(TEXT("r.Lumen.Reflections.MaxBounces")) == 1 && CVarInt(TEXT("r.ScreenPercentage")) == 66;
				Record(1, TEXT("quality_medium"), bOk, FString::Printf(TEXT("LightingMode=%d RTTranslucency=%d ReflBounces=%d ScreenPercentage=%d"),
					CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode")), CVarInt(TEXT("r.RayTracedTranslucency.Allowed")),
					CVarInt(TEXT("r.Lumen.Reflections.MaxBounces")), CVarInt(TEXT("r.ScreenPercentage"))));
				G->SetQualitySetting(false, ECatQuality::Low);
				QC->Phase = 2;
			}
			else if (QC->Phase == 2 && T > 4.f)
			{
				Grass(bShadow, bRT);
				const bool bOk = CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode")) == 0 && CVarInt(TEXT("r.ScreenPercentage")) == 50
					&& CVarInt(TEXT("t.MaxFPS")) == 30 && CVarInt(TEXT("r.Streaming.MipBias")) == 1 && !bShadow && !bRT;
				Record(1, TEXT("quality_low"), bOk, FString::Printf(TEXT("LightingMode=%d ScreenPercentage=%d MaxFPS=%d MipBias=%d grass shadow=%d grass RT=%d"),
					CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode")), CVarInt(TEXT("r.ScreenPercentage")), CVarInt(TEXT("t.MaxFPS")),
					CVarInt(TEXT("r.Streaming.MipBias")), bShadow, bRT));
				G->SetQualitySetting(false, ECatQuality::High);
				QC->Phase = 3;
			}
			else if (QC->Phase == 3 && T > 6.f)
			{
				Grass(bShadow, bRT);
				const bool bOk = CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode")) == 1 && CVarInt(TEXT("r.RayTracedTranslucency.Allowed")) == 1
					&& CVarInt(TEXT("r.Lumen.Reflections.MaxBounces")) == 2 && CVarStr(TEXT("r.ScreenPercentage")) == QC->HighSP
					&& CVarStr(TEXT("r.Streaming.MipBias")) == QC->HighMip && CVarStr(TEXT("t.MaxFPS")) == QC->HighFps && bShadow && bRT;
				Record(1, TEXT("quality_high_restored"), bOk, FString::Printf(TEXT("LightingMode=%d RTTranslucency=%d ScreenPercentage=%s MaxFPS=%s MipBias=%s grass shadow=%d grass RT=%d"),
					CVarInt(TEXT("r.Lumen.HardwareRayTracing.LightingMode")), CVarInt(TEXT("r.RayTracedTranslucency.Allowed")), *CVarStr(TEXT("r.ScreenPercentage")),
					*CVarStr(TEXT("t.MaxFPS")), *CVarStr(TEXT("r.Streaming.MipBias")), bShadow, bRT));
				QC->Phase = 4;
			}
			else if (QC->Phase == 4 && T > 9.f)
			{
				QC->Frames0 = GFrameCounter;
				QC->T0 = FPlatformTime::Seconds();
				QC->Phase = 5;
			}
			else if (QC->Phase == 5 && FPlatformTime::Seconds() - QC->T0 >= 2.0)
			{
				const double Real = (double)(GFrameCounter - QC->Frames0) / (FPlatformTime::Seconds() - QC->T0);
				const bool bOk = FMath::Abs(G->GetFps() - Real) <= 0.15 * Real && G->GetWorstFrameMs() > 0.f;
				Record(1, TEXT("fps_counter"), bOk, FString::Printf(TEXT("HUD %.1f fps (worst frame %.1f ms), engine frame counter %.1f fps over 2 s"),
					G->GetFps(), G->GetWorstFrameMs(), Real));
				return true;
			}
			return false;
		});
	}

	// ---- Gate 3: no lawn grass inside a building ------------------------------------------------
	// Every grass patch against an interior test like the exporter's (lawn_interior_cuts), with the game's collision:
	// under a ceiling 2-8 m up (a downward-facing hit) that goes on 1.2 m out on all 4 sides, and walled in (all 8
	// level traces 1 m up meet something within 8 m). That alone also takes in grass under a tree, or in the slot
	// between a house wall and a garden wall under the eaves, so what fails the gate is a room-like spot whose lawn
	// lies over a floor: a slab top within 15 cm under the lawn's top that is not lawn itself - a yard lawn
	// run on through a house, the case the exporter cuts. Room-like spots over plain ground are counted, not failed.
	AddStep(TEXT("gate3_grass_not_indoors"), 30.f, []() {}, [this](float T)
	{
		UWorld* W = GetWorld();
		FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyGrassIndoors), false);
		for (TActorIterator<ACatCharacter> It(W); It; ++It)
		{
			Q.AddIgnoredActor(*It);
		}
		auto Ceiling = [W, &Q](const FVector& P, FHitResult& H)
		{
			return W->LineTraceSingleByChannel(H, P, P + FVector(0, 0, 800.f), ECC_Visibility, Q) && H.ImpactNormal.Z < -0.5f
				&& H.ImpactPoint.Z - P.Z >= 200.f;
		};
		// the floor test steps down through the stack with complex collision, for the material of each face
		FCollisionQueryParams QF(SCENE_QUERY_STAT(CatVerifyGrassFloor), true);
		QF.bReturnFaceIndex = true;
		QF.bReturnPhysicalMaterial = true;
		for (TActorIterator<ACatCharacter> It(W); It; ++It)
		{
			QF.AddIgnoredActor(*It);
		}
		auto OverFloor = [W, &QF](const ALawnGrassManager* M, const FVector& P)
		{
			FVector From = P;
			double Top = 0.0;
			bool bTop = false;
			for (int32 S = 0; S < 8; ++S)
			{
				FHitResult F;
				if (!W->LineTraceSingleByChannel(F, From, P - FVector(0, 0, 40.f), ECC_Visibility, QF))
				{
					break;
				}
				if (F.ImpactNormal.Z > 0.5f)
				{
					const bool bLawn = M->LawnFamily(F, INDEX_NONE) != INDEX_NONE;
					if (!bTop)
					{
						if (!bLawn)
						{
							break;
						}
						Top = F.ImpactPoint.Z;
						bTop = true;
					}
					else if (!bLawn)
					{
						if (Top - F.ImpactPoint.Z > 15.0)
						{
							return false;
						}
						// complex collision is two-sided, so the underside of a trunk or a chimney sunk into the ground
						// reads as facing up too; a floor is the top of a slab, whose own underside is the next thing below
						auto Mat = [](const FHitResult& R)
						{
							int32 Section = 0;
							return R.GetComponent() ? R.GetComponent()->GetMaterialFromCollisionFaceIndex(R.FaceIndex, Section) : nullptr;
						};
						FHitResult G;
						const FVector Under = F.ImpactPoint - FVector(0, 0, 0.2f);
						return W->LineTraceSingleByChannel(G, Under, Under - FVector(0, 0, 60.f), ECC_Visibility, QF)
							&& G.GetComponent() == F.GetComponent() && Mat(G) == Mat(F);
					}
				}
				From = F.ImpactPoint - FVector(0, 0, 0.2f);
			}
			return false;
		};
		int32 N = 0, Covered = 0, CoveredFloor = 0, Roomy = 0, Indoors = 0;
		TMap<FString, int32> Where;
		TMap<FString, FString> WhereAt;
		const double T0 = FPlatformTime::Seconds();
		for (TActorIterator<ALawnGrassManager> It(W); It; ++It)
		{
			Q.AddIgnoredActor(*It);
			QF.AddIgnoredActor(*It);
			for (const UHierarchicalInstancedStaticMeshComponent* Hc : It->PatchComponents)
			{
				if (!Hc)
				{
					continue;
				}
				for (int32 I = 0; I < Hc->GetInstanceCount(); ++I)
				{
					FTransform X;
					Hc->GetInstanceTransform(I, X, true);
					const FVector P = X.GetLocation() + FVector(0, 0, 9.f);
					++N;
					FHitResult H;
					if (!Ceiling(P, H))
					{
						continue;
					}
					++Covered;
					const bool bFloor = OverFloor(*It, X.GetLocation() + FVector(0, 0, 20.f));
					CoveredFloor += bFloor ? 1 : 0;
					int32 Around = 0;
					for (int32 K = 0; K < 4; ++K)
					{
						FHitResult H2;
						Around += Ceiling(P + FVector(K == 0 ? 120.f : K == 1 ? -120.f : 0.f, K == 2 ? 120.f : K == 3 ? -120.f : 0.f, 0.f), H2) ? 1 : 0;
					}
					if (Around < 4)
					{
						continue;
					}
					int32 Walls = 0;
					for (int32 K = 0; K < 8; ++K)
					{
						FHitResult H3;
						const FVector A = P + FVector(0, 0, 91.f);
						Walls += W->LineTraceSingleByChannel(H3, A, A + FRotator(0.f, 45.f * K, 0.f).Vector() * 800.f, ECC_Visibility, Q) ? 1 : 0;
					}
					if (Walls < 8)
					{
						continue;
					}
					++Roomy;
					if (!bFloor)
					{
						continue;
					}
					++Indoors;
					// keyed by the ceiling's mesh and a 10 m cell, so each room shows up with a place to look
					const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(H.GetComponent());
					const FString Key = FString::Printf(TEXT("%s@(%d,%d)"), SMC && SMC->GetStaticMesh() ? *SMC->GetStaticMesh()->GetName() : TEXT("?"),
						(int32)FMath::FloorToInt(P.X / 1000.f), (int32)FMath::FloorToInt(P.Y / 1000.f));
					if (!WhereAt.Contains(Key))
					{
						WhereAt.Add(Key, FString::Printf(TEXT("at (%.0f %.0f %.0f) ceiling %.0f cm"), P.X, P.Y, P.Z, H.ImpactPoint.Z - P.Z));
					}
					Where.FindOrAdd(Key)++;
				}
			}
		}
		Where.ValueSort([](int32 A, int32 B) { return A > B; });
		FString List;
		int32 Shown = 0;
		for (const TPair<FString, int32>& KV : Where)
		{
			if (Shown < 6)
			{
				List += FString::Printf(TEXT(" %s x%d;"), *KV.Key, KV.Value);
			}
			if (Shown++ < 60)
			{
				UE_LOG(LogCatVerify, Display, TEXT("  grass indoors: %5d patches, ceiling %s %s"), KV.Value, *KV.Key, *WhereAt[KV.Key]);
			}
		}
		Record(3, TEXT("grass_not_indoors"), N > 0 && Indoors == 0, FString::Printf(TEXT("%d of %d grass patches indoors, over a floor (%d under a roof or a tree, %d of those over a floor; %d walled in over plain ground) in %.1f s%s"),
			Indoors, N, Covered, CoveredFloor, Roomy - Indoors, FPlatformTime::Seconds() - T0, *List));
		return true;
	});

	// ---- Gate 3: perches ----------------------------------------------------------------------
	AddStep(TEXT("gate3_perches"), 420.f, [this]()
	{
		PerchTries.Reset();
		PerchIdx = 0;
		PerchPhase = 0;
		PerchPass = 0;
		ACatCharacter* Cat = PlayerCat();
		const UCatWorldData* D = UCatWorldData::Get(this);
		if (!Cat || !D)
		{
			return;
		}
		ResetCat(Cat);
		const float R = Cat->GetCapsuleComponent()->GetScaledCapsuleRadius();
		const float HH = Cat->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		for (const FCatPerch& P : D->GetPerches())
		{
			FPerchTry Try;
			Try.Id = P.Id;
			Try.Top = P.Top;
			Try.Radius = FMath::Max(P.Extent.X, P.Extent.Y) * 0.5f + 25.f;
			for (float Dist : { 60.f, 85.f, 115.f, 150.f, 190.f })
			{
				for (int32 A = 0; A < 12; ++A)
				{
					const FVector Dir = FRotator(0.f, A * 30.f, 0.f).Vector();
					const float Out = FMath::Max(P.Extent.X, P.Extent.Y) * 0.5f;
					const FVector XY = P.Top + Dir * (Dist + Out * 0.5f);
					for (float StartZ : { P.Top.Z - 8.f, P.Top.Z + 40.f })
					{
						FVector Hit, N;
						if (!TraceFloor(FVector(XY.X, XY.Y, StartZ), 260.f, Hit, N) || N.Z < 0.75f)
						{
							continue;
						}
						const float Gain = P.Top.Z - Hit.Z;
						if (FMath::Abs(Gain) < 22.f || Gain > 200.f || Gain < -140.f)
						{
							continue;
						}
						if (!CapsuleFree(Hit + FVector(0, 0, HH + 2.f), R, HH))
						{
							continue;
						}
						// Same room: clear line from the cat's head to just above the perch.
						FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyLos), false);
						for (ACatCharacter* C : AllCats())
						{
							Q.AddIgnoredActor(C);
						}
						FHitResult H;
						if (GetWorld()->LineTraceSingleByChannel(H, Hit + FVector(0, 0, 30.f), P.Top + FVector(0, 0, 20.f), ECC_Visibility, Q))
						{
							continue;
						}
						Try.Starts.Add(Hit);
					}
				}
			}
			PerchTries.Add(MoveTemp(Try));
		}
	}, [this](float T)
	{
		ACatCharacter* Cat = PlayerCat();
		if (!Cat || PerchIdx >= PerchTries.Num())
		{
			TArray<TSharedPtr<FJsonValue>> Log;
			for (const FString& S : PerchLog)
			{
				Log.Add(MakeShared<FJsonValueString>(S));
			}
			TSharedPtr<FJsonObject> X = MakeShared<FJsonObject>();
			X->SetArrayField(TEXT("perches"), Log);
			Record(3, TEXT("perch_landings_ge_15"), PerchPass >= 15, FString::Printf(TEXT("%d of %d perches landed by the jump solver"), PerchPass, PerchTries.Num()), X);
			return true;
		}
		FPerchTry& P = PerchTries[PerchIdx];
		const double Now = FPlatformTime::Seconds();
		auto NextPerch = [&](bool bOk, const FString& Why)
		{
			PerchLog.Add(FString::Printf(TEXT("%s: %s (%s)"), *P.Id.ToString(), bOk ? TEXT("landed") : TEXT("failed"), *Why));
			UE_LOG(LogCatVerify, Display, TEXT("  perch %s %s (%s)"), *P.Id.ToString(), bOk ? TEXT("landed") : TEXT("FAILED"), *Why);
			PerchPass += bOk ? 1 : 0;
			++PerchIdx;
			PerchPhase = 0;
		};
		switch (PerchPhase)
		{
		case 0: // place at the next candidate start
		{
			if (P.StartIdx >= P.Starts.Num() || P.StartIdx >= 8)
			{
				NextPerch(false, P.Starts.Num() == 0 ? TEXT("no reachable floor start found") : TEXT("no candidate start produced a clear arc"));
				return false;
			}
			const FVector S = P.Starts[P.StartIdx++];
			Teleport(Cat, S, (P.Top - S).Rotation().Yaw);
			PerchPhase = 1;
			PhaseStart = Now;
			return false;
		}
		case 1: // settle, then jump
		{
			if (Now - PhaseStart < 0.35)
			{
				return false;
			}
			if (Cat->GetCharacterMovement()->IsFalling())
			{
				if (Now - PhaseStart > 2.0)
				{
					PerchPhase = 0;
				}
				return false;
			}
			Cat->FaceLocation(P.Top);
			if (!Cat->JumpComp->JumpToLocation(P.Top, true))
			{
				PerchPhase = 0;
				return false;
			}
			bSawAirborne = false;
			PerchPhase = 2;
			PhaseStart = Now;
			return false;
		}
		case 2: // in flight -> landed
		{
			UCharacterMovementComponent* M = Cat->GetCharacterMovement();
			bSawAirborne |= M->IsFalling() || M->IsFlying();
			if (Now - PhaseStart > 4.0)
			{
				NextPerch(false, TEXT("never landed"));
				return false;
			}
			if (bSawAirborne && M->IsMovingOnGround())
			{
				PerchPhase = 3;
				PhaseStart = Now;
			}
			return false;
		}
		case 3: // stable on top?
		{
			if (Now - PhaseStart < 0.5)
			{
				return false;
			}
			const FVector F = Feet(Cat);
			const float D2 = FVector::Dist2D(F, P.Top);
			const float DZ = F.Z - P.Top.Z;
			const bool bOk = D2 <= P.Radius && FMath::Abs(DZ) <= 14.f && Cat->GetCharacterMovement()->IsMovingOnGround();
			if (bOk)
			{
				NextPerch(true, FString::Printf(TEXT("feet %.0f cm from target, dz %.1f, attempt %d"), D2, DZ, P.StartIdx));
			}
			else
			{
				UE_LOG(LogCatVerify, Verbose, TEXT("  perch %s attempt %d missed: d2 %.0f dz %.1f"), *P.Id.ToString(), P.StartIdx, D2, DZ);
				PerchPhase = 0;
			}
			return false;
		}
		default:
			return false;
		}
	});

	// ---- Gate 3: crouch under beds and tables -------------------------------------------------
	// AI cats reach perches through ballistic nav links; they are built once the runtime navmesh exists.
	AddStep(TEXT("gate3_ai_jump_links"), 90.f, []() {}, [this](float T)
	{
		int32 NumLinks = 0, NumPerches = 0;
		TSet<FName> Linked;
		for (TActorIterator<ACatNavJumpLinkBuilder> It(GetWorld()); It; ++It)
		{
			NumLinks += It->GetNumLinks();
			for (const FCatJumpLinkInfo& I : It->GetLinkInfo())
			{
				Linked.Add(I.PerchId);
			}
		}
		if (const UCatWorldData* D = UCatWorldData::Get(this))
		{
			NumPerches = D->GetPerches().Num();
		}
		if (NumLinks == 0 && T < 85.f)
		{
			return false;
		}
		Record(3, TEXT("ai_jump_links"), NumLinks > 0,
			FString::Printf(TEXT("%d nav jump links reach %d of %d perches"), NumLinks, Linked.Num(), NumPerches));
		return true;
	});

	AddStep(TEXT("gate3_crouch_under"), 120.f, [this]()
	{
		UnderTries.Reset();
		UnderIdx = 0;
		UnderPhase = 0;
		UnderPass = UnderBedPass = UnderTablePass = 0;
		const UCatWorldData* D = UCatWorldData::Get(this);
		ACatCharacter* Cat = PlayerCat();
		if (!D || !Cat)
		{
			return;
		}
		ResetCat(Cat);
		for (const FCatPerch& P : D->GetPerches())
		{
			const FString Id = P.Id.ToString();
			const bool bBed = Id.Contains(TEXT("bed")) && !Id.Contains(TEXT("headboard"));
			const bool bTable = Id.Contains(TEXT("table"));
			if (!bBed && !bTable)
			{
				continue;
			}
			// Find a floor point just outside the footprint, then the same floor height under the centre.
			for (int32 A = 0; A < 8; ++A)
			{
				const FVector Dir = FRotator(0.f, A * 45.f, 0.f).Vector();
				const float Out = FMath::Max(P.Extent.X, P.Extent.Y) * 0.5f + 30.f;
				FVector Hit, N;
				const FVector XY = P.Top + Dir * Out;
				if (!TraceFloor(FVector(XY.X, XY.Y, P.Top.Z - 10.f), 250.f, Hit, N) || N.Z < 0.8f || P.Top.Z - Hit.Z < 20.f)
				{
					continue;
				}
				if (!CapsuleFree(Hit + FVector(0, 0, 15.f), 10.f, 13.f))
				{
					continue;
				}
				const FVector Under = FVector(P.Top.X, P.Top.Y, Hit.Z) - Dir * FMath::Min(P.Extent.X, P.Extent.Y) * 0.15f;
				UnderTries.Add({ P.Id, Hit, Under });
				break;
			}
		}
	}, [this](float T)
	{
		ACatCharacter* Cat = PlayerCat();
		if (!Cat || UnderIdx >= UnderTries.Num())
		{
			Record(3, TEXT("crouch_fits_under_bed_and_table"), UnderBedPass >= 1 && UnderTablePass >= 1,
				FString::Printf(TEXT("%d/%d crawl-unders (beds %d, tables %d)"), UnderPass, UnderTries.Num(), UnderBedPass, UnderTablePass));
			return true;
		}
		FUnderTry& U = UnderTries[UnderIdx];
		const double Now = FPlatformTime::Seconds();
		if (UnderPhase == 0)
		{
			ResetCat(Cat);
			Teleport(Cat, U.Outside, (U.Under - U.Outside).Rotation().Yaw);
			UnderPhase = 1;
			PhaseStart = Now;
			return false;
		}
		if (UnderPhase == 1)
		{
			if (Now - PhaseStart < 0.4)
			{
				return false;
			}
			Cat->SetCrouchHeld(true);
			UnderPhase = 2;
			PhaseStart = Now;
			return false;
		}
		if (UnderPhase == 2)
		{
			const FVector Dir = (U.Under - Feet(Cat)).GetSafeNormal2D();
			Cat->AddMovementInput(Dir, 1.f);
			const float D2 = FVector::Dist2D(Feet(Cat), U.Under);
			if (D2 < 14.f || Now - PhaseStart > 4.0)
			{
				const bool bCrouched = Cat->bIsCrouched;
				const bool bOk = D2 < 22.f && bCrouched;
				// A standing capsule must not fit at the reached point if the clearance is below the standing height.
				const bool bStandFits = CapsuleFree(Cat->GetActorLocation() + FVector(0, 0, 13.f - 8.f + 1.f), 10.f, 13.f);
				const FString Id = U.Id.ToString();
				if (bOk)
				{
					++UnderPass;
					UnderBedPass += Id.Contains(TEXT("bed")) ? 1 : 0;
					UnderTablePass += Id.Contains(TEXT("table")) ? 1 : 0;
				}
				FString Clearance = TEXT("");
				if (!bOk)
				{
					// What is above the floor under the centre, and what stops a crouched capsule on the way in?
					FCollisionQueryParams Q(SCENE_QUERY_STAT(CatVerifyUnder), true);
					Q.AddIgnoredActor(Cat);
					FHitResult Up;
					const FVector Floor = U.Under + FVector(0, 0, 1.f);
					const bool bUp = GetWorld()->LineTraceSingleByChannel(Up, Floor, Floor + FVector(0, 0, 150.f), ECC_Pawn, Q);
					FHitResult Sw;
					const float CrouchHalf = ACatCharacter::CrouchRadius;
					const FVector A = U.Outside + FVector(0, 0, CrouchHalf + 2.4f), Bv = U.Under + FVector(0, 0, CrouchHalf + 2.4f);
					const bool bSw = GetWorld()->SweepSingleByChannel(Sw, A, Bv, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(ACatCharacter::CrouchRadius, CrouchHalf), Q);
					Clearance = FString::Printf(TEXT(", underside %s, crouched sweep %s"),
						bUp ? *FString::Printf(TEXT("%.1f cm above floor (%s)"), Up.ImpactPoint.Z - U.Under.Z, Up.GetActor() ? *Up.GetActor()->GetActorNameOrLabel() : TEXT("?")) : TEXT("open"),
						bSw ? *FString::Printf(TEXT("blocked by %s/%s at %s n=%s"), Sw.GetActor() ? *Sw.GetActor()->GetActorNameOrLabel() : TEXT("?"),
							Sw.GetComponent() ? *Sw.GetComponent()->GetName() : TEXT("?"), *Sw.ImpactPoint.ToCompactString(), *Sw.ImpactNormal.ToCompactString()) : TEXT("clear"));
				}
				UE_LOG(LogCatVerify, Display, TEXT("  under %s: %s (dist %.0f, crouched %d, standing capsule fits %d%s)"), *Id, bOk ? TEXT("ok") : TEXT("FAILED"), D2, bCrouched, bStandFits, *Clearance);
				Metrics->SetStringField(FString::Printf(TEXT("under_%s"), *Id), FString::Printf(TEXT("%s dist=%.0f crouched=%d stand_fits=%d"), bOk ? TEXT("ok") : TEXT("fail"), D2, bCrouched, bStandFits));
				Cat->SetCrouchHeld(false);
				Cat->UnCrouch();
				UnderPhase = 0;
				++UnderIdx;
			}
			return false;
		}
		return false;
	});

	// ---- Gate 4: doors ------------------------------------------------------------------------
	AddStep(TEXT("gate4_doors"), 120.f, [this]()
	{
		DoorIds = { TEXT("DF1_FrontDouble_L"), TEXT("DF1_FrontDouble_R"), TEXT("Door_1F_JackJill"), TEXT("Door_1F_CoatLouver"), TEXT("SideGate"), TEXT("DB1_PatioSlider") };
		DoorIdx = 0;
		DoorPhase = 0;
		DoorPass = 0;
		ResetCat(PlayerCat());
	}, [this](float T)
	{
		ACatCharacter* Cat = PlayerCat();
		if (!Cat || DoorIdx >= DoorIds.Num())
		{
			Record(4, TEXT("doors_open_on_swipe"), DoorPass == DoorIds.Num(), FString::Printf(TEXT("%d/%d doors opened by a paw swipe"), DoorPass, DoorIds.Num()));
			return true;
		}
		const double Now = FPlatformTime::Seconds();
		const FName Id = DoorIds[DoorIdx];
		auto Done = [&](bool bOk, const FString& Why)
		{
			Record(4, FString::Printf(TEXT("door_%s"), *Id.ToString()), bOk, Why);
			DoorPass += bOk ? 1 : 0;
			if (AInteractableDoor* D = CurDoor.Get())
			{
				D->Close();
			}
			++DoorIdx;
			DoorPhase = 0;
		};
		switch (DoorPhase)
		{
		case 0:
		{
			CurDoor = nullptr;
			for (TActorIterator<AInteractableDoor> It(GetWorld()); It; ++It)
			{
				if (It->DoorId == Id)
				{
					CurDoor = *It;
				}
			}
			if (!CurDoor.IsValid())
			{
				Done(false, TEXT("door actor not found in map"));
				return false;
			}
			if (CurDoor->IsOpen())
			{
				CurDoor->Close();
			}
			// Neighbouring doors left open can occupy the floor in front of this one (Jack & Jill bath).
			NeighbourDoors.Reset();
			for (TActorIterator<AInteractableDoor> It(GetWorld()); It; ++It)
			{
				if (*It != CurDoor.Get() && It->IsOpen() && FVector::Dist(It->GetActorLocation(), CurDoor->GetActorLocation()) < 300.f)
				{
					It->Close();
					NeighbourDoors.Add(*It);
				}
			}
			DoorPhase = 1;
			PhaseStart = Now;
			return false;
		}
		case 1:
		{
			AInteractableDoor* D = CurDoor.Get();
			bool bNeighbourMoving = false;
			for (const TWeakObjectPtr<AInteractableDoor>& N : NeighbourDoors)
			{
				bNeighbourMoving |= N.IsValid() && N->IsMoving();
			}
			if (!D || D->IsMoving() || bNeighbourMoving || Now - PhaseStart < 0.2)
			{
				return Now - PhaseStart > 6.0 ? (Done(false, TEXT("door never settled closed")), false) : false;
			}
			DoorClosedXf = D->Leaf->GetComponentTransform();
			const FBoxSphereBounds B = D->Leaf->Bounds;
			const FVector Normal = B.BoxExtent.X < B.BoxExtent.Y ? FVector(1, 0, 0) : FVector(0, 1, 0);
			const float Half = FMath::Min(B.BoxExtent.X, B.BoxExtent.Y);
			bool bPlaced = false;
			// Search in front of the leaf on both sides: three distances x three lateral offsets along the leaf.
			const FVector Along = FVector::CrossProduct(FVector::UpVector, Normal);
			const float Width = FMath::Max(B.BoxExtent.X, B.BoxExtent.Y);
			for (float Side : { 1.f, -1.f })
			{
				for (float Dist : { 27.f, 40.f, 55.f })
				{
					for (float Lat : { 0.f, -0.5f, 0.5f })
					{
						const FVector P = B.Origin + Normal * Side * (Half + Dist) + Along * Lat * Width;
						FVector Hit, N;
						if (TraceFloor(FVector(P.X, P.Y, B.Origin.Z), B.BoxExtent.Z + 60.f, Hit, N, D) && N.Z > 0.75f && CapsuleFree(Hit + FVector(0, 0, 15.f), 10.f, 13.f))
						{
							// face the leaf centre so the swipe reaches it
							const FVector ToLeaf = FVector(B.Origin.X, B.Origin.Y, Hit.Z) - Hit;
							Teleport(Cat, Hit, ToLeaf.Rotation().Yaw);
							DoorCatSide = Normal * Side;
							bPlaced = true;
							break;
						}
					}
					if (bPlaced)
					{
						break;
					}
				}
				if (bPlaced)
				{
					break;
				}
			}
			if (!bPlaced)
			{
				FString Why;
				for (float Side : { 1.f, -1.f })
				{
					const FVector P = B.Origin + Normal * Side * (Half + 27.f);
					Why += FString::Printf(TEXT(" side%+.0f: %s;"), Side, *DescribeSpot(FVector(P.X, P.Y, B.Origin.Z), B.BoxExtent.Z + 60.f, D));
				}
				Done(false, FString::Printf(TEXT("no free floor in front of the door (leaf %s ext %s):%s"), *B.Origin.ToCompactString(), *B.BoxExtent.ToCompactString(), *Why));
				return false;
			}
			DoorPhase = 2;
			PhaseStart = Now;
			return false;
		}
		case 2:
		{
			if (Now - PhaseStart < 0.4)
			{
				return false;
			}
			Cat->SetActorRotation(FRotator(0.f, (-DoorCatSide).Rotation().Yaw, 0.f));
			Cat->RequestSwipe();
			DoorPhase = 3;
			PhaseStart = Now;
			return false;
		}
		case 3:
		{
			AInteractableDoor* D = CurDoor.Get();
			const double Wait = D && D->DoorType == ECatDoorType::Sliding ? 1.4 : 1.0;
			if (Now - PhaseStart < Wait)
			{
				return false;
			}
			const FTransform Xf = D->Leaf->GetComponentTransform();
			const float Angle = FMath::RadiansToDegrees(DoorClosedXf.GetRotation().AngularDistance(Xf.GetRotation()));
			const float Slide = FVector::Dist(Xf.GetLocation(), DoorClosedXf.GetLocation());
			bool bOk = D->IsOpen();
			FString Why;
			if (D->DoorType == ECatDoorType::Sliding)
			{
				bOk &= Slide >= D->SlideTravel * 0.5f;
				Why = FString::Printf(TEXT("open=%d slid %.0f cm of %.0f"), D->IsOpen(), Slide, D->SlideTravel);
			}
			else
			{
				// The free edge must swing away from the cat.
				const FVector FreeClosed = DoorClosedXf.TransformPosition(FVector(60.f, 0, 0));
				const FVector FreeNow = Xf.TransformPosition(FVector(60.f, 0, 0));
				const float Away = FVector::DotProduct(FreeNow - FreeClosed, DoorCatSide);
				bOk &= Angle >= 60.f && Away < 0.f;
				Why = FString::Printf(TEXT("open=%d swung %.0f deg, away-from-cat %.0f cm"), D->IsOpen(), Angle, -Away);
			}
			Done(bOk, Why);
			return false;
		}
		default:
			return false;
		}
	});

	// ---- Gate 4: props (Chaos impulses, no tunnelling) ----------------------------------------
	AddStep(TEXT("gate4_props"), 30.f, [this]()
	{
		Props.Reset();
		ACatCharacter* Cat = PlayerCat();
		if (!Cat)
		{
			return;
		}
		ResetCat(Cat);
		TMap<FName, int32> PerCategory;
		for (TActorIterator<ASwattableProp> It(GetWorld()); It && Props.Num() < 12; ++It)
		{
			ASwattableProp* P = *It;
			int32& N = PerCategory.FindOrAdd(P->Category);
			if (N >= 2 || !P->Mesh || (!P->Mesh->IsSimulatingPhysics() && !P->Mesh->BodyInstance.bSimulatePhysics))
			{
				continue;
			}
			++N;
			// Earlier steps (perch jumps, doors) can leave a prop wedged somewhere; test it where the level put it.
			P->ResetToRest();
			FPropTrack TR;
			TR.Prop = P;
			TR.Start = P->Mesh->GetComponentLocation();
			TR.Last = P->Mesh->GetCenterOfMass();
			Props.Add(TR);
		}
		Metrics->SetBoolField(TEXT("props_swiped"), false);
	}, [this](float T)
	{
		if (!Metrics->GetBoolField(TEXT("props_swiped")))
		{
			if (T < 0.3f)
			{
				return false; // let the teleported bodies settle into the physics scene first
			}
			Metrics->SetBoolField(TEXT("props_swiped"), true);
			FRandomStream Rng(7931);
			for (FPropTrack& TR : Props)
			{
				if (ASwattableProp* P = TR.Prop.Get())
				{
					TR.Start = P->Mesh->GetComponentLocation();
					TR.Last = P->Mesh->GetCenterOfMass();
					const FVector Dir = FRotator(0.f, Rng.FRandRange(0.f, 360.f), 0.f).Vector();
					P->HandlePawSwipe(PlayerCat(), P->Mesh->Bounds.Origin - Dir * 15.f, (Dir + FVector(0, 0, 0.25f)).GetSafeNormal());
				}
			}
		}
		if (T < 5.3f)
		{
			return false;
		}
		int32 Moved = 0, Tunnels = 0, Below = 0;
		TArray<TSharedPtr<FJsonValue>> Arr;
		for (const FPropTrack& TR : Props)
		{
			ASwattableProp* P = TR.Prop.Get();
			if (!P)
			{
				continue;
			}
			const FVector End = P->Mesh->GetComponentLocation();
			const bool bMoved = TR.PeakSpeed > 30.f;
			const bool bOutOfWorld = End.Z < -50.f;
			Moved += bMoved ? 1 : 0;
			Tunnels += TR.bTunnel ? 1 : 0;
			Below += bOutOfWorld ? 1 : 0;
			Arr.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("%s [%s %.2f kg]: peak %.0f cm/s, travelled %.0f cm%s%s"),
				*P->PropId.ToString(), *P->Category.ToString(), P->MassKg, TR.PeakSpeed, FVector::Dist(TR.Start, End),
				TR.bTunnel ? *(TEXT(", TUNNEL ") + TR.TunnelInfo) : TEXT(""), bOutOfWorld ? TEXT(", FELL OUT") : TEXT(""))));
		}
		TSharedPtr<FJsonObject> X = MakeShared<FJsonObject>();
		X->SetArrayField(TEXT("props"), Arr);
		Record(4, TEXT("prop_impulses"), Props.Num() > 0 && Moved == Props.Num(), FString::Printf(TEXT("%d/%d props moved by the swipe impulse"), Moved, Props.Num()), X);
		Record(4, TEXT("prop_no_tunnelling"), Props.Num() > 0 && Tunnels == 0 && Below == 0, FString::Printf(TEXT("%d tunnelled, %d fell out of the world"), Tunnels, Below));
		Props.Reset();
		return true;
	});

	// ---- Gate 4: fight (standoff -> brawl -> flee) --------------------------------------------
	AddStep(TEXT("gate4_fight"), 40.f, [this]()
	{
		FightStates.Reset();
		LastFightSwipe = 0.0;
		FightSwipes = 0;
		LastCaptureLogTick = -1;
		ACatCharacter* P = PlayerCat();
		ACatCharacter* O = CatById((uint8)ECatId::Oreo);
		if (!P || !O)
		{
			return;
		}
		ResetCat(P);
		ResetCat(O);
		// Open, level 1F floor with room for both cats side by side: search the house footprint.
		bool bPlaced = false;
		for (float X = 150.f; X <= 1100.f && !bPlaced; X += 50.f)
		{
			for (float Y = -1350.f; Y <= -100.f && !bPlaced; Y += 50.f)
			{
				FVector Hit, N, Hit2, N2;
				if (!TraceFloor(FVector(X, Y, 60.f), 120.f, Hit, N) || N.Z < 0.95f || Hit.Z > 40.f)
				{
					continue;
				}
				const FVector Other = Hit + FVector(42.f, 0.f, 0.f);
				if (!TraceFloor(Other + FVector(0, 0, 40.f), 60.f, Hit2, N2) || FMath::Abs(Hit2.Z - Hit.Z) > 3.f)
				{
					continue;
				}
				// generous clearance around both cats so the fight can move
				// (a capsule's half height is at least its radius, so lift the probe by radius + 2 cm)
				const FVector Lift(0.f, 0.f, 26.f);
				if (CapsuleFree(Hit + Lift, 24.f, 24.f) && CapsuleFree(Hit2 + Lift, 24.f, 24.f) &&
					CapsuleFree(Hit + FVector(-60.f, 0, 0) + Lift, 24.f, 24.f) && CapsuleFree(Hit2 + FVector(60.f, 0, 0) + Lift, 24.f, 24.f))
				{
					Teleport(P, Hit, 0.f);
					Teleport(O, Hit2, 180.f);
					Metrics->SetStringField(TEXT("fight_spot"), Hit.ToCompactString());
					bPlaced = true;
				}
			}
		}
		Metrics->SetBoolField(TEXT("fight_placed"), bPlaced);
		if (!bPlaced)
		{
			UE_LOG(LogCatVerify, Warning, TEXT("fight: no open floor spot found for two cats"));
		}
	}, [this](float T)
	{
		ACatCharacter* P = PlayerCat();
		ACatCharacter* O = CatById((uint8)ECatId::Oreo);
		if (!P || !O)
		{
			Record(4, TEXT("fight_sequence"), false, TEXT("cats missing"));
			return true;
		}
		FightStates.Add((uint8)P->CombatComp->GetState());
		FightStates.Add((uint8)O->CombatComp->GetState());
		const bool bFled = FightStates.Contains((uint8)ECatFightState::Flee);
		if (bFled && T > 1.f)
		{
			const bool bStand = FightStates.Contains((uint8)ECatFightState::Standoff);
			const bool bBrawl = FightStates.Contains((uint8)ECatFightState::Brawl) || FightStates.Contains((uint8)ECatFightState::Tussle);
			Record(4, TEXT("fight_standoff_brawl_flee"), bStand && bBrawl && bFled,
				FString::Printf(TEXT("standoff=%d brawl=%d tussle=%d knockdown=%d flee=%d in %.1f s"), bStand,
					FightStates.Contains((uint8)ECatFightState::Brawl), FightStates.Contains((uint8)ECatFightState::Tussle),
					FightStates.Contains((uint8)ECatFightState::Knockdown), bFled, T));
			ResetCat(P);
			ResetCat(O);
			return true;
		}
		const double Now = FPlatformTime::Seconds();
		if (FMath::FloorToInt(T) != LastCaptureLogTick)
		{
			LastCaptureLogTick = FMath::FloorToInt(T);
			UE_LOG(LogCatVerify, Display, TEXT("  fight t=%.0f P[%s comp %.0f inv %d] O[%s comp %.0f inv %d] dist %.0f dz %.0f swipes %d"), T,
				*UEnum::GetValueAsString(P->CombatComp->GetState()), P->CombatComp->GetComposure(), P->CombatComp->IsInvulnerable() ? 1 : 0,
				*UEnum::GetValueAsString(O->CombatComp->GetState()), O->CombatComp->GetComposure(), O->CombatComp->IsInvulnerable() ? 1 : 0,
				FVector::Dist2D(P->GetActorLocation(), O->GetActorLocation()), O->GetActorLocation().Z - P->GetActorLocation().Z, FightSwipes);
		}
		const ECatFightState S = P->CombatComp->GetState();
		const bool bCanAct = S == ECatFightState::Calm || S == ECatFightState::Standoff || S == ECatFightState::Brawl;
		const bool bStandoffDone = S != ECatFightState::Standoff || P->CombatComp->GetStateTime() > 1.1f;
		if (bCanAct && bStandoffDone && Now - LastFightSwipe > 0.45)
		{
			// Close in and swipe the opponent.
			const FVector ToO = (O->GetActorLocation() - P->GetActorLocation()).GetSafeNormal2D();
			if (FVector::Dist2D(O->GetActorLocation(), P->GetActorLocation()) > 40.f)
			{
				P->SetActorLocation(O->GetActorLocation() - ToO * 36.f, true);
			}
			P->FaceLocation(O->GetActorLocation());
			P->RequestSwipe();
			++FightSwipes;
			LastFightSwipe = Now;
		}
		if (T > 38.f)
		{
			Record(4, TEXT("fight_standoff_brawl_flee"), false, FString::Printf(TEXT("no flee within %.0f s (states seen: %d)"), T, FightStates.Num()));
			ResetCat(P);
			ResetCat(O);
			return true;
		}
		return false;
	});

	// ---- Arrow keys orbit the camera like the mouse (laptops without one) ----------------------
	// Real key events through the player input and the gameplay mapping context: Right held 1 s, then Up held 0.6 s.
	// Expected at 120 / 75 deg/s with the 0.3 s ramp from 35%: about +108 deg yaw, then +45 deg pitch (the ramp
	// carries over: the action stays triggered when Up is pressed in the frame Right is released).
	{
		struct FArrowLook { FRotator Start; float Yaw = 0.f; int32 Phase = 0; };
		TSharedRef<FArrowLook> AL = MakeShared<FArrowLook>();
		auto Key = [this](const FKey& K, EInputEvent E)
		{
			if (APlayerController* P = PC())
			{
				P->InputKey(FInputKeyEventArgs(nullptr, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), K, E, FPlatformTime::Cycles64()));
			}
		};
		AddStep(TEXT("gate4_arrow_look"), 10.f, [this, AL, Key]()
		{
			AL->Phase = 0;
			if (APlayerController* P = PC())
			{
				P->SetControlRotation(FRotator(-12.f, 0.f, 0.f));
				AL->Start = P->GetControlRotation();
			}
			Key(EKeys::Right, IE_Pressed);
		}, [this, AL, Key](float T)
		{
			APlayerController* P = PC();
			if (!P)
			{
				Record(4, TEXT("arrow_keys_orbit"), false, TEXT("no player controller"));
				return true;
			}
			if (AL->Phase == 0 && T >= 1.0f)
			{
				Key(EKeys::Right, IE_Released);
				AL->Yaw = FRotator::NormalizeAxis(P->GetControlRotation().Yaw - AL->Start.Yaw);
				Key(EKeys::Up, IE_Pressed);
				AL->Phase = 1;
			}
			else if (AL->Phase == 1 && T >= 1.6f)
			{
				Key(EKeys::Up, IE_Released);
				const float Pitch = FRotator::NormalizeAxis(P->GetControlRotation().Pitch - AL->Start.Pitch);
				const bool bOk = AL->Yaw > 85.f && AL->Yaw < 130.f && Pitch > 30.f && Pitch < 55.f;
				Record(4, TEXT("arrow_keys_orbit"), bOk,
					FString::Printf(TEXT("Right 1.0 s: yaw %+.1f deg (expect ~+108); Up 0.6 s: pitch %+.1f deg (expect ~+45)"), AL->Yaw, Pitch));
				P->SetControlRotation(AL->Start);
				return true;
			}
			return false;
		});
	}

	// ---- Gate 4: 3-cat Easter-egg dance party -------------------------------------------------
	AddStep(TEXT("gate4_egg_party"), 20.f, [this]()
	{
		ACatCharacter* P = PlayerCat();
		AEasterEggTrigger* Egg = nullptr;
		for (TActorIterator<AEasterEggTrigger> It(GetWorld()); It; ++It)
		{
			if (It->EggId == TEXT("family_tv") || !Egg)
			{
				Egg = *It;
			}
		}
		if (!P || !Egg)
		{
			Record(4, TEXT("egg_found"), false, TEXT("no AEasterEggTrigger / player"));
			return;
		}
		// Start from a quiet house: an egg set off earlier (e.g. by a cat swatting near it) would already be active,
		// so the real swipe below would have nothing to trigger and its dancers may already have stopped.
		for (TActorIterator<AEasterEggTrigger> It(GetWorld()); It; ++It)
		{
			if (It->IsActive())
			{
				UE_LOG(LogCatVerify, Display, TEXT("  egg %s was already active; deactivating for the test"), *It->EggId.ToString());
				It->Deactivate();
			}
		}
		for (ACatCharacter* C : AllCats())
		{
			ResetCat(C);
		}
		const FBoxSphereBounds B = Egg->Box->Bounds;
		const FVector Normal = B.BoxExtent.X < B.BoxExtent.Y ? FVector(1, 0, 0) : FVector(0, 1, 0);
		const float Half = FMath::Min(B.BoxExtent.X, B.BoxExtent.Y);
		bool bPlaced = false;
		FVector Front = B.Origin;
		for (float Side : { 1.f, -1.f })
		{
			for (float Off : { 22.f, 30.f, 40.f })
			{
				const FVector Pt = B.Origin + Normal * Side * (Half + Off);
				FVector Hit, N;
				if (TraceFloor(FVector(Pt.X, Pt.Y, B.Origin.Z + B.BoxExtent.Z), B.BoxExtent.Z * 2.f + 200.f, Hit, N) && N.Z > 0.75f && CapsuleFree(Hit + FVector(0, 0, 15.f), 10.f, 13.f))
				{
					// Stand on the support surface so the swipe sweep (feet-2..feet+24 cm) reaches the box.
					if (Hit.Z > B.Origin.Z - B.BoxExtent.Z - 26.f)
					{
						Teleport(P, Hit, (-Normal * Side).Rotation().Yaw);
						Front = Hit + Normal * Side * 60.f;
						bPlaced = true;
						break;
					}
				}
			}
			if (bPlaced)
			{
				break;
			}
		}
		Metrics->SetBoolField(TEXT("egg_player_placed_for_real_swipe"), bPlaced);
		// Bring the two AI cats inside the join radius.
		int32 Placed = 0;
		for (ACatCharacter* C : AllCats())
		{
			if (C == P)
			{
				continue;
			}
			for (int32 A = 0; A < 16 && Placed < 2; ++A)
			{
				const FVector Pt = B.Origin + FRotator(0.f, A * 22.5f, 0.f).Vector() * (140.f + 30.f * Placed);
				FVector Hit, N;
				if (TraceFloor(FVector(Pt.X, Pt.Y, B.Origin.Z), 300.f, Hit, N) && N.Z > 0.75f && CapsuleFree(Hit + FVector(0, 0, 15.f), 10.f, 13.f) && FVector::Dist(Hit, B.Origin) < Egg->JoinRadius - 50.f)
				{
					Teleport(C, Hit, (B.Origin - Hit).Rotation().Yaw);
					++Placed;
					break;
				}
			}
		}
		bEggSwiped = bEggFallback = false;
		Metrics->SetNumberField(TEXT("egg_swipe_tries"), 0);
	}, [this](float T)
	{
		ACatCharacter* P = PlayerCat();
		AEasterEggTrigger* Egg = nullptr;
		for (TActorIterator<AEasterEggTrigger> It(GetWorld()); It; ++It)
		{
			if (It->EggId == TEXT("family_tv") || !Egg)
			{
				Egg = *It;
			}
		}
		if (!P || !Egg)
		{
			return true;
		}
		// Up to three real swipes (0.45 s, 1.05 s, 1.65 s): the previous step can leave the cat mid-recovery
		// (knockdown / flee / swipe cooldown), which rejects or delays a single attempt.
		const int32 Tries = (int32)Metrics->GetNumberField(TEXT("egg_swipe_tries"));
		if (!Egg->IsActive() && Tries < 3 && T > 0.45f + 0.6f * Tries)
		{
			const bool bAccepted = P->RequestSwipe();
			Metrics->SetNumberField(TEXT("egg_swipe_tries"), Tries + 1);
			UE_LOG(LogCatVerify, Display, TEXT("  egg swipe %d: accepted=%d locked=%d dist=%.0f cm"), Tries + 1, bAccepted ? 1 : 0,
				P->IsMovementLocked() ? 1 : 0, FVector::Dist2D(P->GetActorLocation(), Egg->GetActorLocation()));
			bEggSwiped = true;
		}
		if (bEggSwiped && !bEggFallback && T > 2.4f && !Egg->IsActive())
		{
			Record(4, TEXT("egg_real_swipe"), false, TEXT("paw swipe did not reach the egg trigger; activating directly"));
			Egg->Activate(P);
			bEggFallback = true;
		}
		if (T < 4.5f)
		{
			return false;
		}
		if (!bEggFallback)
		{
			Record(4, TEXT("egg_real_swipe"), Egg->IsActive(), FString::Printf(TEXT("%s activated by paw swipe"), *Egg->EggId.ToString()));
		}
		int32 Dancing = 0;
		for (ACatCharacter* C : AllCats())
		{
			Dancing += C->IsDancing() ? 1 : 0;
		}
		Record(4, TEXT("egg_three_cat_dance_party"), Egg->IsActive() && Dancing == 3, FString::Printf(TEXT("egg active=%d, dancing cats=%d"), Egg->IsActive(), Dancing));
		Egg->Deactivate();
		for (ACatCharacter* C : AllCats())
		{
			ResetCat(C);
		}
		return true;
	});

	// ---- Gate 1: frame pacing (Lumen, the only gameplay mode; the path tracer is photo mode only) ----
	for (ECatRenderMode Mode : { ECatRenderMode::LumenHWRT })
	{
		const FString Label = Mode == ECatRenderMode::PathTracer ? TEXT("mode1_pathtracer") : TEXT("mode2_lumen");
		// Camera to pan during the window and its authored rotation (restored afterwards for the reference captures).
		TSharedRef<TPair<TWeakObjectPtr<ACameraActor>, FRotator>> Pan = MakeShared<TPair<TWeakObjectPtr<ACameraActor>, FRotator>>();
		AddStep(TEXT("gate1_perf_") + Label, 300.f, [this, Mode, Pan]()
		{
			if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
			{
				G->ApplyMode(Mode);
			}
			ACameraActor* Cam = ViewFromCamera(TEXT("Cam_09"));
			Pan->Key = Cam;
			Pan->Value = Cam ? Cam->GetActorRotation() : FRotator::ZeroRotator;
			FrameTimes.Reset();
		}, [this, Label, Pan](float T)
		{
			// Pan the camera slowly (as the follow camera does in play): a static view lets the path tracer
			// finish its samples and idle, which would time empty frames instead of real rendering. Up to 60 deg/s
			// keeps every frame above the path tracer's 0.18 deg camera-move invalidation threshold.
			ACameraActor* Cam = Pan->Key.Get();
			if (Cam)
			{
				Cam->SetActorRotation(Pan->Value + FRotator(0.f, 30.f * FMath::Sin(T * 2.f), 0.f));
			}
			// Warm up for 2 s and until the shader queue is empty, then measure a clean 6 s window;
			// any shader compile that starts inside the window restarts it.
			if (T < 2.f || ShaderJobsPending())
			{
				bMeasuring = false;
				FrameTimes.Reset();
				return false;
			}
			if (!bMeasuring)
			{
				bMeasuring = true;
				MeasureStart = FPlatformTime::Seconds();
				return false;
			}
			if (FPlatformTime::Seconds() - MeasureStart < 6.0)
			{
				return false;
			}
			bMeasuring = false;
			if (Cam)
			{
				Cam->SetActorRotation(Pan->Value);
			}
			double Sum = 0;
			for (float F : FrameTimes)
			{
				Sum += F;
			}
			const double Avg = Sum / FMath::Max(1, FrameTimes.Num());
			const double Med = Percentile(FrameTimes, 0.5), P95 = Percentile(FrameTimes, 0.95), P99 = Percentile(FrameTimes, 0.99);
			TSharedPtr<FJsonObject> X = MakeShared<FJsonObject>();
			X->SetNumberField(TEXT("frames"), FrameTimes.Num());
			X->SetNumberField(TEXT("avg_fps"), 1000.0 / FMath::Max(0.01, Avg));
			X->SetNumberField(TEXT("median_ms"), Med);
			X->SetNumberField(TEXT("p95_ms"), P95);
			X->SetNumberField(TEXT("p99_ms"), P99);
			Metrics->SetObjectField(TEXT("perf_") + Label, X);
			// Smooth pacing: the 99th percentile frame stays within 2x the median (no hitching).
			Record(1, TEXT("frame_pacing_") + Label, FrameTimes.Num() > 30 && P99 <= Med * 2.0,
				FString::Printf(TEXT("%.1f fps avg, median %.2f ms, p95 %.2f ms, p99 %.2f ms"), 1000.0 / FMath::Max(0.01, Avg), Med, P95, P99), X);
			return true;
		});
	}

	// ---- Gate 1 / Phase 6: reference captures, path tracer + Lumen ----------------------------
	const TCHAR* RefCams[] = { TEXT("Cam_01_Ext_Front_House"), TEXT("Cam_04_Ext_Backyard_Pool"), TEXT("Cam_07_Int_Family_Kitchen"), TEXT("Cam_09_Int_Dining_Living_Stairs"), TEXT("Cam_13_Int_Master_Bedroom") };
	for (const TCHAR* CamC : RefCams)
	{
		const FString Cam = CamC;
		const bool bInterior = Cam.Contains(TEXT("_Int_"));
		for (ECatRenderMode Mode : { ECatRenderMode::PathTracer, ECatRenderMode::LumenHWRT })
		{
			const bool bPT = Mode == ECatRenderMode::PathTracer;
			const FString Label = bPT ? TEXT("PT") : TEXT("Lumen");
			AddStep(FString::Printf(TEXT("capture_%s_%s"), *Label, *Cam), 600.f, [this, Cam, Mode, bPT]()
			{
				ShowHUD(false);
				// Switch cameras unpaused: while the world is paused the renderer keeps each view's previous-frame
				// matrices read-only (bStatePrevViewInfoIsReadOnly), so a camera change made after pausing reads as
				// a large camera move on every frame and the path tracer never accumulates past 1 spp. The poll
				// below pauses again once a few frames have rendered from the reference camera.
				if (APlayerController* P = PC())
				{
					P->SetPause(false);
				}
				if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
				{
					G->ApplyMode(Mode);
				}
				if (bPT)
				{
					SetCVar(TEXT("r.PathTracing.SamplesPerPixel"), FString::FromInt(CaptureSPP));
					SetCVar(TEXT("r.PathTracing.TemporalDenoiser"), TEXT("0"));
					// The scene is paused and static, but UI / effect MIDs still write parameters every frame,
					// and each write restarts accumulation; ignore those for the still capture.
					SetCVar(TEXT("r.PathTracing.InvalidateOnMaterialParameterChange"), TEXT("0"));
					// Non-blocking RTPSO creation renders missing hit shaders with an opaque black fallback and
					// restarts accumulation whenever the pipeline grows; block once instead for the reference still.
					SetCVar(TEXT("r.RayTracing.NonBlockingPipelineCreation"), TEXT("0"));
				}
				SetCVar(TEXT("r.ScreenPercentage"), TEXT("100"));
				ViewFromCamera(Cam.Left(6));
				Metrics->SetNumberField(TEXT("capture_start_frame_") + Cam, (double)GFrameCounter);
				Metrics->SetNumberField(TEXT("capture_start_time_") + Cam, FPlatformTime::Seconds());
			}, [this, Cam, Label, bPT, bInterior](float T)
			{
				if (!EnsureCaptureViewportSize())
				{
					// Accumulation restarts at the new size anyway. Unpause too: the projection changes with the
					// size, and while paused the renderer's frozen previous-frame matrices would reset every frame.
					if (APlayerController* P = PC())
					{
						P->SetPause(false);
					}
					Metrics->SetNumberField(TEXT("capture_start_frame_") + Cam, (double)GFrameCounter);
					Metrics->SetNumberField(TEXT("capture_start_time_") + Cam, FPlatformTime::Seconds());
					return false;
				}
				if (!GetWorld()->IsPaused())
				{
					// Pausing also freezes the temporal histories. The path tracer only needs the new camera in the
					// previous-frame matrices (3 frames). Lumen's screen probes and radiance cache must converge
					// first, otherwise the capture keeps the blotchy GI from the first frames after the cut.
					const double RunFrames = (double)GFrameCounter - Metrics->GetNumberField(TEXT("capture_start_frame_") + Cam);
					const double RunTime = FPlatformTime::Seconds() - Metrics->GetNumberField(TEXT("capture_start_time_") + Cam);
					if (bPT ? RunFrames >= 3.0 : (RunFrames >= 60.0 && RunTime >= 3.0))
					{
						if (APlayerController* P = PC())
						{
							P->SetPause(true);
						}
						Metrics->SetNumberField(TEXT("capture_start_frame_") + Cam, (double)GFrameCounter);
						Metrics->SetNumberField(TEXT("capture_start_time_") + Cam, FPlatformTime::Seconds());
					}
					return false;
				}
				if (ShaderJobsPending())
				{
					// restart accumulation / settling once every material is compiled
					Metrics->SetNumberField(TEXT("capture_start_frame_") + Cam, (double)GFrameCounter);
					Metrics->SetNumberField(TEXT("capture_start_time_") + Cam, FPlatformTime::Seconds());
					return false;
				}
				if (Metrics->HasField(TEXT("capture_start_time_") + Cam))
				{
					T = (float)(FPlatformTime::Seconds() - Metrics->GetNumberField(TEXT("capture_start_time_") + Cam));
				}
				if (FMath::FloorToInt(T * 2.f) != LastCaptureLogTick)
				{
					LastCaptureLogTick = FMath::FloorToInt(T * 2.f);
					static IConsoleVariable* SppVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.PathTracing.SamplesPerPixel"));
					int32 Target = 0;
					const int32 Samples = PathTracerSamples(&Target);
					UE_LOG(LogCatVerify, Display, TEXT("  capture %s t=%.1f paused=%d camera_refreshes=%d spp_cvar=%d pt_samples=%d/%d"), *Cam, T,
						GetWorld()->IsPaused() ? 1 : 0, CameraRefreshes, SppVar ? SppVar->GetInt() : -1, Samples, Target);
				}
				const double StartFrame = Metrics->GetNumberField(TEXT("capture_start_frame_") + Cam);
				const double Frames = (double)GFrameCounter - StartFrame;
				const int32 PTSamples = bPT ? PathTracerSamples() : -1;
				const bool bPTConverged = PTSamples < 0 ? Frames >= CaptureSPP + 12 : PTSamples >= CaptureSPP;
				const bool bReady = bPT ? (bPTConverged && T > 1.5f && Frames > 8) : (T > 3.0f && Frames > 30);
				if (!bReady)
				{
					return false;
				}
				TArray<FColor> Px;
				FIntPoint Size;
				const FString File = FString::Printf(TEXT("UE_%s_%s.png"), *Label, *Cam);
				const int32 Shot = PollCapture(File, Px, Size);
				if (Shot == 0)
				{
					return false;
				}
				const bool bSaved = Shot > 0;
				Record(1, FString::Printf(TEXT("capture_%s_%s"), *Label, *Cam), bSaved, FString::Printf(TEXT("%s %dx%d after %.0f frames / %.1f s"), *File, Size.X, Size.Y, Frames, T));
				if (bSaved)
				{
					CompareWithReference(Cam, Label, Px, Size, bInterior);
				}
				return true;
			});
		}
	}

	AddStep(TEXT("restore"), 5.f, [this]()
	{
		SetCVar(TEXT("r.PathTracing.InvalidateOnMaterialParameterChange"), TEXT("1"));
		SetCVar(TEXT("r.RayTracing.NonBlockingPipelineCreation"), TEXT("1"));
		if (APlayerController* P = PC())
		{
			P->SetPause(false);
			if (ACatCharacter* C = PlayerCat())
			{
				P->SetViewTarget(C);
			}
		}
		if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
		{
			G->ApplyMode(ECatRenderMode::LumenHWRT);
		}
		for (ACatCharacter* C : AllCats())
		{
			if (ACatAIController* AI = Cast<ACatAIController>(C->GetController()))
			{
				AI->bHoldForScript = false;
			}
		}
		ShowHUD(true);
	}, [](float) { return true; });
}

// ---------------------------------------------------------------------------------------------
// Graphics audit (-CatGfxAudit)

namespace
{
	FVector JsonVec(const TSharedPtr<FJsonObject>& O, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (O->TryGetArrayField(Field, A) && A->Num() >= 3)
		{
			return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		}
		return FVector::ZeroVector;
	}
}

void ACatVerificationRunner::StageAuditCats(const TArray<TSharedPtr<FJsonValue>>& Cats)
{
	TSet<ACatCharacter*> Used;
	for (const TSharedPtr<FJsonValue>& V : Cats)
	{
		const TSharedPtr<FJsonObject> O = V->AsObject();
		if (!O.IsValid())
		{
			continue;
		}
		const FString Name = O->GetStringField(TEXT("cat"));
		ACatCharacter* Cat = nullptr;
		for (ACatCharacter* C : AllCats())
		{
			if (Name.Equals(CatClips::CatName(C->CatId), ESearchCase::IgnoreCase))
			{
				Cat = C;
			}
		}
		if (!Cat)
		{
			UE_LOG(LogCatVerify, Warning, TEXT("gfx audit: no cat named %s"), *Name);
			continue;
		}
		// scenes.json gives the floor contact point (the GLB origin sits between the paws on the floor) and the
		// facing yaw; the capsule bottom is the mesh origin (ACatCharacter offsets the mesh by -HalfHeight - MinZ).
		const float HH = Cat->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		Cat->SetActorHiddenInGame(false);
		Cat->SetActorLocationAndRotation(JsonVec(O, TEXT("pos_ue")) + FVector(0, 0, HH), FRotator(0.f, (float)O->GetNumberField(TEXT("yaw_ue")), 0.f),
			false, nullptr, ETeleportType::TeleportPhysics);
		const ECatClip Clip = CatClips::FromName(O->GetStringField(TEXT("clip")));
		Cat->BeginAuditPose(Clip == ECatClip::MAX ? ECatClip::Idle_Stand : Clip, (float)O->GetNumberField(TEXT("time")));
		Used.Add(Cat);
	}
	for (ACatCharacter* C : AllCats())
	{
		if (!Used.Contains(C))
		{
			C->SetActorHiddenInGame(true);
			C->BeginAuditPose(ECatClip::Idle_Stand, 0.f);
		}
	}
}

void ACatVerificationRunner::BuildGraphicsAuditSteps()
{
	FString ScenesPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("GraphicsAudit/scenes.json"));
	FString ScenesOverride;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatGfxScenes="), ScenesOverride))
	{
		ScenesPath = FPaths::ConvertRelativePathToFull(ScenesOverride);
	}
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Text, *ScenesPath) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		AddStep(TEXT("gfx_scenes"), 1.f, [this, ScenesPath]() { Record(1, TEXT("gfx_scenes"), false, TEXT("cannot read ") + ScenesPath); }, [](float) { return true; });
		return;
	}
	FString ShotFilter, ModeFilter;
	FParse::Value(FCommandLine::Get(), TEXT("CatGfxShots="), ShotFilter, false);
	FParse::Value(FCommandLine::Get(), TEXT("CatGfxModes="), ModeFilter, false);
	TArray<FString> Prefixes;
	ShotFilter.ParseIntoArray(Prefixes, TEXT(","), true);

	struct FAuditShot
	{
		FCatCameraShot Cam;
		TArray<TSharedPtr<FJsonValue>> Cats;
		FString Kind;
	};
	TArray<FAuditShot> Shots;
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("shots")))
	{
		const TSharedPtr<FJsonObject> O = V->AsObject();
		const FString Name = O->GetStringField(TEXT("name"));
		bool bWanted = Prefixes.Num() == 0;
		for (const FString& P : Prefixes)
		{
			bWanted |= Name.StartsWith(P.TrimStartAndEnd());
		}
		if (!bWanted)
		{
			continue;
		}
		FAuditShot S;
		S.Cam.Name = FName(*Name);
		S.Cam.Position = JsonVec(O, TEXT("pos_ue"));
		S.Cam.Forward = JsonVec(O, TEXT("forward_ue")).GetSafeNormal();
		S.Cam.Up = JsonVec(O, TEXT("up_ue")).GetSafeNormal();
		S.Cam.HFovDeg = (float)O->GetNumberField(TEXT("hfov_deg"));
		S.Cam.EvExposure = (float)O->GetNumberField(TEXT("ev_exposure"));
		S.Cam.bOutdoor = O->GetStringField(TEXT("env_mode")).StartsWith(TEXT("outdoor"));
		S.Cam.Aspect = FIntPoint(1600, 1200);
		const TArray<TSharedPtr<FJsonValue>>* AspectArr = nullptr;
		if (O->TryGetArrayField(TEXT("aspect"), AspectArr) && AspectArr->Num() == 2)
		{
			S.Cam.Aspect = FIntPoint((int32)(*AspectArr)[0]->AsNumber(), (int32)(*AspectArr)[1]->AsNumber());
		}
		const TArray<TSharedPtr<FJsonValue>>* CatsArr = nullptr;
		if (O->TryGetArrayField(TEXT("cats"), CatsArr))
		{
			S.Cats = *CatsArr;
		}
		S.Kind = O->GetStringField(TEXT("kind"));
		Shots.Add(MoveTemp(S));
	}
	UE_LOG(LogCatVerify, Display, TEXT("gfx audit: %d shots from %s"), Shots.Num(), *ScenesPath);

	AddStep(TEXT("wait_world"), 300.f, nullptr, [this](float T) // first launch compiles shaders for minutes
	{
		UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this);
		return Sel && Sel->IsActive() && Sel->NumCats() == 3 && T > 2.5f && !ShaderJobsPending();
	});
	// The selection screen as the player first sees it (Mode 2, UI on), once per focused cat.
	IFileManager::Get().MakeDirectory(*(OutDir / TEXT("Selection")), true);
	for (int32 FocusIdx : { 1, 0, 2 })
	{
		AddStep(FString::Printf(TEXT("gfx_selection_focus%d"), FocusIdx), 120.f, [this, FocusIdx]()
		{
			if (UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this))
			{
				Sel->SetFocus(FocusIdx);
			}
		}, [this, FocusIdx](float T)
		{
			if (T < (FocusIdx == 1 ? 5.f : 2.5f) || !EnsureCaptureViewportSize() || ShaderJobsPending())
			{
				return false;
			}
			TArray<FColor> Px;
			FIntPoint Size;
			const FString File = FString::Printf(TEXT("Selection/Selection_Focus%d.png"), FocusIdx);
			const int32 R = PollCapture(File, Px, Size, /*bShowUI*/ true);
			if (R == 0)
			{
				return false;
			}
			Record(1, FString::Printf(TEXT("gfx_selection_focus%d"), FocusIdx), R > 0, File);
			return true;
		});
	}
	AddStep(TEXT("gfx_setup"), 15.f, [this]()
	{
		if (APlayerController* P = PC())
		{
			P->ConsoleCommand(TEXT("DisableAllScreenMessages"));
		}
		// Ray-tracing geometry footprint (sizes r.RayTracing.ResidentGeometryMemoryPoolSizeInMB): top BLASes + total.
		GEngine->Exec(GetWorld(), TEXT("D3D12.DumpRayTracingGeometries 25"), *GLog);
		// diagnostics: -CatGfxExec="r.Water.SingleLayer 0;r.Foo 1" runs console commands before the captures
		FString ExecList;
		if (FParse::Value(FCommandLine::Get(), TEXT("CatGfxExec="), ExecList, false))
		{
			TArray<FString> Cmds;
			ExecList.ParseIntoArray(Cmds, TEXT(";"), true);
			for (const FString& Cmd : Cmds)
			{
				UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY exec: %s"), *Cmd.TrimStartAndEnd());
				GEngine->Exec(GetWorld(), *Cmd.TrimStartAndEnd(), *GLog);
			}
		}
		if (UCatSelectionSubsystem* Sel = UCatSelectionSubsystem::Get(this); Sel && Sel->IsActive())
		{
			Sel->Confirm(PC(), 0);
		}
	}, [this](float T)
	{
		if (T < 2.5f)
		{
			return false;
		}
		ShowHUD(false);
		for (ACatCharacter* C : AllCats())
		{
			ResetCat(C);
			if (ACatAIController* AI = Cast<ACatAIController>(C->GetController()))
			{
				AI->bHoldForScript = true;
				AI->StopMovement();
			}
		}
		StageAuditCats({});
		// The vacuum drives around: park it where the Blender scene has it.
		const UCatWorldData* D = UCatWorldData::Get(this);
		for (TActorIterator<ARoborockVacuum> It(GetWorld()); It; ++It)
		{
			It->SetActorTickEnabled(false);
			if (D)
			{
				It->SetActorLocation(D->RoborockSpawn, false, nullptr, ETeleportType::TeleportPhysics);
			}
		}
		Record(1, TEXT("gfx_setup"), true, FString::Printf(TEXT("%d cats held and hidden"), AllCats().Num()));
		return true;
	});

	// Optional Lumen diagnostics after each Mode 2 shot: -CatGfxLumenViz=3,5,8,13 (r.Lumen.Visualize modes:
	// 3 Lumen Scene, 5 surface-cache coverage, 8 albedo, 9 normals, 12 direct, 13 indirect lighting).
	FString VizFilter;
	FParse::Value(FCommandLine::Get(), TEXT("CatGfxLumenViz="), VizFilter, false);
	TArray<FString> VizModes;
	VizFilter.ParseIntoArray(VizModes, TEXT(","), true);
	if (VizModes.Num())
	{
		IFileManager::Get().MakeDirectory(*(OutDir / TEXT("Diagnostics/LumenViz")), true);
	}

	struct FAuditPass
	{
		ECatRenderMode Mode;
		FString Dir;
		FString Exec;
	};
	TArray<FAuditPass> Passes;
	// A/B diagnostics in one launch: -CatGfxVariants="base=|rc0=r.Lumen.ScreenProbeGather.RadianceCache 0" captures the
	// Mode 2 shots once per variant into Diagnostics/Variants/<name>/. Commands apply cumulatively (console priority),
	// so a variant restores anything an earlier one changed.
	FString VariantList;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatGfxVariants="), VariantList, false) && !VariantList.IsEmpty())
	{
		TArray<FString> Variants;
		VariantList.ParseIntoArray(Variants, TEXT("|"), true);
		for (const FString& V : Variants)
		{
			FString VName, VCmds;
			if (!V.Split(TEXT("="), &VName, &VCmds))
			{
				VName = V;
			}
			// a "pt_" name captures the variant with the path tracer instead of Lumen
			VName = VName.TrimStartAndEnd();
			Passes.Add({ VName.StartsWith(TEXT("pt_")) ? ECatRenderMode::PathTracer : ECatRenderMode::LumenHWRT, TEXT("Diagnostics/Variants/") + VName, VCmds });
		}
	}
	else
	{
		if (ModeFilter.IsEmpty() || ModeFilter.Contains(TEXT("2")))
		{
			Passes.Add({ ECatRenderMode::LumenHWRT, TEXT("Mode2_Lumen"), FString() }); // first: no pipeline-wide recompiles between its shots
		}
		if (ModeFilter.IsEmpty() || ModeFilter.Contains(TEXT("1")))
		{
			Passes.Add({ ECatRenderMode::PathTracer, TEXT("Mode1_PathTracer"), FString() });
		}
	}
	for (const FAuditPass& Pass : Passes)
	{
		const ECatRenderMode Mode = Pass.Mode;
		const bool bPT = Mode == ECatRenderMode::PathTracer;
		const FString Dir = Pass.Dir;
		IFileManager::Get().MakeDirectory(*(OutDir / Dir), true);
		if (!Pass.Exec.IsEmpty())
		{
			AddStep(TEXT("gfx_variant_") + FPaths::GetCleanFilename(Dir), 5.f, [this, Pass]()
			{
				TArray<FString> Cmds;
				Pass.Exec.ParseIntoArray(Cmds, TEXT(";"), true);
				for (const FString& Cmd : Cmds)
				{
					const FString C = Cmd.TrimStartAndEnd();
					UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY variant %s exec: %s"), *Pass.Dir, *C);
					// Lighting decomposition: "cat.light.sun <scale>" / "cat.light.sky <scale>" scale the level's sun and
					// sky light relative to their authored intensity (captured on first use).
					if (C.StartsWith(TEXT("cat.light.sun ")) || C.StartsWith(TEXT("cat.light.sky ")))
					{
						static TMap<TWeakObjectPtr<ULightComponentBase>, float> Authored;
						const bool bSun = C.StartsWith(TEXT("cat.light.sun "));
						const float Scale = FCString::Atof(*C.RightChop(14));
						for (TObjectIterator<ULightComponentBase> It; It; ++It)
						{
							ULightComponentBase* L = *It;
							if (L->GetWorld() != GetWorld() || (bSun ? !L->IsA<UDirectionalLightComponent>() : !L->IsA<USkyLightComponent>()))
							{
								continue;
							}
							if (!Authored.Contains(L))
							{
								Authored.Add(L, L->Intensity);
							}
							const float I = Authored[L] * Scale;
							if (UDirectionalLightComponent* D = Cast<UDirectionalLightComponent>(L))
							{
								D->SetIntensity(I);
							}
							else if (USkyLightComponent* S = Cast<USkyLightComponent>(L))
							{
								S->SetIntensity(I);
							}
							UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY light %s intensity %.1f"), *L->GetName(), I);
						}
						continue;
					}
					// "cat.gfx.settle <s>": unpaused Lumen convergence time per shot (default 4 s / 90 frames).
					if (C.StartsWith(TEXT("cat.gfx.settle ")))
					{
						GfxLumenSettleSeconds() = FMath::Max(1.f, FCString::Atof(*C.RightChop(15)));
						continue;
					}
					if (C.StartsWith(TEXT("cat.gfx.orbit ")))
					{
						TArray<FString> Args;
						C.RightChop(14).ParseIntoArrayWS(Args);
						GfxOrbit().X = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 0.f;
						GfxOrbit().Y = Args.Num() > 1 ? FMath::Max(0.02f, FCString::Atof(*Args[1])) : 0.4f;
						GfxOrbit().Z = Args.Num() > 2 && Args[2] == TEXT("cat") ? 1.f : 0.f;
						continue;
					}
					// "cat.gfx.hide <a,b,..>": hide every static mesh component whose mesh name contains one of the tokens
					// (isolates which mesh feeds a Lumen artefact); "cat.gfx.hide" alone restores the previous set.
					if (C.StartsWith(TEXT("cat.gfx.hide")))
					{
						static TArray<TWeakObjectPtr<UStaticMeshComponent>> Hidden;
						for (const TWeakObjectPtr<UStaticMeshComponent>& W : Hidden)
						{
							if (W.IsValid())
							{
								W->SetVisibility(true);
							}
						}
						Hidden.Reset();
						TArray<FString> Tokens;
						C.RightChop(12).TrimStartAndEnd().ParseIntoArray(Tokens, TEXT(","), true);
						for (TObjectIterator<UStaticMeshComponent> It; It && Tokens.Num(); ++It)
						{
							UStaticMeshComponent* SMC = *It;
							const UStaticMesh* SM = SMC->GetStaticMesh();
							if (SMC->GetWorld() != GetWorld() || !SM || !SMC->IsVisible())
							{
								continue;
							}
							const FString MeshName = SM->GetName();
							if (Tokens.ContainsByPredicate([&MeshName](const FString& T) { return MeshName.Contains(T.TrimStartAndEnd()); }))
							{
								SMC->SetVisibility(false);
								Hidden.Add(SMC);
								UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY hide %s (%s)"), *MeshName, *SMC->GetOwner()->GetName());
							}
						}
						continue;
					}
					// "cat.mat.scalar <token> <param> <value>": per-material A/B without a world rebuild. Every material slot
					// whose material (or a dynamic instance's parent) name contains <token> gets a dynamic instance with
					// the scalar parameter overridden (e.g. "cat.mat.scalar FrostedWindow DaylightGlow 0").
					if (C.StartsWith(TEXT("cat.mat.scalar ")))
					{
						TArray<FString> Args;
						C.RightChop(15).ParseIntoArrayWS(Args);
						if (Args.Num() == 3)
						{
							const FName Param(*Args[1]);
							const float Value = FCString::Atof(*Args[2]);
							int32 Count = 0;
							for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
							{
								UPrimitiveComponent* Prim = *It;
								if (Prim->GetWorld() != GetWorld())
								{
									continue;
								}
								for (int32 Slot = 0; Slot < Prim->GetNumMaterials(); ++Slot)
								{
									UMaterialInterface* Mat = Prim->GetMaterial(Slot);
									UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Mat);
									const UMaterialInterface* Named = MID && MID->Parent ? MID->Parent.Get() : Mat;
									if (!Named || !Named->GetName().Contains(Args[0]))
									{
										continue;
									}
									if (!MID)
									{
										MID = UMaterialInstanceDynamic::Create(Mat, Prim);
										Prim->SetMaterial(Slot, MID);
									}
									MID->SetScalarParameterValue(Param, Value);
									++Count;
								}
							}
							UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY mat %s %s=%g on %d slots"), *Args[0], *Args[1], Value, Count);
						}
						continue;
					}
					// Post-process settings have no cvars: "cat.pp.LumenDiffuseColorBoost <v>" sets it on every volume.
					if (C.StartsWith(TEXT("cat.pp.LumenDiffuseColorBoost ")))
					{
						const float V = FCString::Atof(*C.RightChop(30));
						for (TActorIterator<APostProcessVolume> It(GetWorld()); It; ++It)
						{
							It->Settings.bOverride_LumenDiffuseColorBoost = true;
							It->Settings.LumenDiffuseColorBoost = V;
						}
						continue;
					}
					GEngine->Exec(GetWorld(), *C, *GLog);
				}
			}, [](float T) { return T > 0.5f; });
		}
		for (const FAuditShot& Shot : Shots)
		{
			const FString Name = Shot.Cam.Name.ToString();
			const FString Key = FString::Printf(TEXT("gfx_%s_%s%s"), bPT ? TEXT("m1") : TEXT("m2"), *Name,
				Pass.Exec.IsEmpty() && !Dir.StartsWith(TEXT("Diagnostics")) ? TEXT("") : *(TEXT("@") + FPaths::GetCleanFilename(Dir)));
			AddStep(Key, 600.f, [this, Shot, Mode, bPT, Key]()
			{
				// Same sequencing as the legacy captures: switch the view unpaused (the renderer keeps previous-frame
				// matrices read-only while paused), let the path tracer see the new camera for 3 frames or Lumen
				// converge for 60 frames / 3 s, then pause and accumulate.
				if (APlayerController* P = PC())
				{
					P->SetPause(false);
				}
				if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
				{
					G->ApplyMode(Mode);
				}
				if (bPT)
				{
					SetCVar(TEXT("r.PathTracing.SamplesPerPixel"), FString::FromInt(CaptureSPP));
					SetCVar(TEXT("r.PathTracing.TemporalDenoiser"), TEXT("0"));
					SetCVar(TEXT("r.PathTracing.InvalidateOnMaterialParameterChange"), TEXT("0"));
					SetCVar(TEXT("r.RayTracing.NonBlockingPipelineCreation"), TEXT("0"));
					// Match Cycles' indirect clamp (sample_clamp_indirect = 30, absolute scene-linear). UE clamps
					// pre-exposed radiance; with PreExposure = 1.2 * 2^ev / k and UE luminance = k * Cycles linear,
					// the equivalent limit is 30 * 1.2 * 2^ev. A fixed low clamp starves sun-bounce-lit rooms.
					const float Clamp = 36.f * FMath::Pow(2.f, Shot.Cam.EvExposure);
					SetCVar(TEXT("r.PathTracing.MaxPathIntensity"), FString::SanitizeFloat(Clamp));
					Metrics->SetNumberField(TEXT("pt_max_path_intensity_") + Shot.Cam.Name.ToString(), Clamp);
				}
				StageAuditCats(Shot.Cats);
				ViewFromShot(Shot.Cam);
				Metrics->SetNumberField(TEXT("capture_start_frame_") + Key, (double)GFrameCounter);
				Metrics->SetNumberField(TEXT("capture_start_time_") + Key, FPlatformTime::Seconds());
			}, [this, Shot, Key, Dir, bPT](float T)
			{
				auto Restart = [this, &Key]()
				{
					Metrics->SetNumberField(TEXT("capture_start_frame_") + Key, (double)GFrameCounter);
					Metrics->SetNumberField(TEXT("capture_start_time_") + Key, FPlatformTime::Seconds());
				};
				if (!EnsureCaptureViewportSize())
				{
					if (APlayerController* P = PC())
					{
						P->SetPause(false);
					}
					Restart();
					return false;
				}
				const double RunFrames = (double)GFrameCounter - Metrics->GetNumberField(TEXT("capture_start_frame_") + Key);
				const double RunTime = FPlatformTime::Seconds() - Metrics->GetNumberField(TEXT("capture_start_time_") + Key);
				const bool bOrbit = !bPT && GfxOrbit().X != 0.f;
				if (bOrbit)
				{
					// start pose and pivot, once per shot: turn in place, or ("cat") the game's chase view of the cat nearest the
					// view axis - 145 cm back, 24 cm above her, the shot's heading - held through the settle so there is no cut
					struct FOrbit { FVector Pivot, Pos, Fwd, Up; };
					static TMap<FString, FOrbit> Orbits;
					if (!Orbits.Contains(Key))
					{
						FOrbit O{ Shot.Cam.Position, Shot.Cam.Position, Shot.Cam.Forward, Shot.Cam.Up };
						float Best = 0.9f;
						for (TActorIterator<ACatCharacter> It(GetWorld()); It && GfxOrbit().Z > 0.f; ++It)
						{
							const FVector To = It->GetActorLocation() - Shot.Cam.Position;
							const float Cos = FVector::DotProduct(To.GetSafeNormal(), Shot.Cam.Forward);
							if (Cos > Best)
							{
								Best = Cos;
								O.Pivot = It->GetActorLocation() + FVector(0, 0, 24.f);
								const FVector H = FVector(To.X, To.Y, 0.f).GetSafeNormal();
								O.Pos = O.Pivot - H * 145.f;
								O.Fwd = H;
								O.Up = FVector::UpVector;
							}
						}
						Orbits.Add(Key, O);
						if (GfxOrbit().Z > 0.f)
						{
							ShotCamera->GetCameraComponent()->SetFieldOfView(68.f);
						}
					}
					const FOrbit& O = Orbits[Key];
					const FString StartField = TEXT("orbit_start_") + Key;
					if (!Metrics->HasField(StartField))
					{
						OrbitCamera(ShotCamera, O.Pos, O.Fwd, O.Up, O.Pivot, 0.f);
						if (RunFrames < 22.5 * GfxLumenSettleSeconds() || RunTime < GfxLumenSettleSeconds())
						{
							return false;
						}
						Metrics->SetNumberField(StartField, FPlatformTime::Seconds());
					}
					const double OT = FPlatformTime::Seconds() - Metrics->GetNumberField(StartField);
					const float Deg = GfxOrbit().X * (float)OT;
					OrbitCamera(ShotCamera, O.Pos, O.Fwd, O.Up, O.Pivot, Deg);
					if (OT < GfxOrbit().Y && !bShotRequested)
					{
						return false;
					}
					if (!bShotRequested)
					{
						UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY gfx orbit %s: %.0f deg/s, %.2f s, %.1f deg"),
							*Key, GfxOrbit().X, OT, Deg);
					}
				}
				else if (!GetWorld()->IsPaused())
				{
					// GPU time of the settle's second half (the GPU's own frame timer; the first half warms up)
					const FString GSum = TEXT("gpu_sum_") + Key, GN = TEXT("gpu_n_") + Key;
					if (RunFrames <= 1.0)
					{
						Metrics->SetNumberField(GSum, 0.0);
						Metrics->SetNumberField(GN, 0.0);
					}
					else if (!bPT && RunTime >= 0.5 * GfxLumenSettleSeconds())
					{
						Metrics->SetNumberField(GSum, Metrics->GetNumberField(GSum) + FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0)));
						Metrics->SetNumberField(GN, Metrics->GetNumberField(GN) + 1.0);
					}
					if (bPT ? RunFrames >= 3.0 : (RunFrames >= 22.5 * GfxLumenSettleSeconds() && RunTime >= GfxLumenSettleSeconds()))
					{
						if (!bPT)
						{
							// unpaused Lumen settle = the shot rendered continuously: its mean frame time compares variant cost
							const double Ms = 1000.0 * RunTime / FMath::Max(1.0, RunFrames);
							const double Gpu = Metrics->GetNumberField(GSum) / FMath::Max(1.0, Metrics->GetNumberField(GN));
							Metrics->SetNumberField(TEXT("settle_ms_per_frame_") + Key, Ms);
							Metrics->SetNumberField(TEXT("settle_gpu_ms_") + Key, Gpu);
							UE_LOG(LogCatVerify, Display, TEXT("CATSIM_VERIFY gfx settle %s: %.0f frames in %.1f s = %.2f ms/frame, GPU %.2f ms (%.0f frames)"),
								*Key, RunFrames, RunTime, Ms, Gpu, Metrics->GetNumberField(GN));
						}
						if (APlayerController* P = PC())
						{
							P->SetPause(true);
						}
						Restart();
					}
					return false;
				}
				if (!bOrbit && ShaderJobsPending())
				{
					Restart();
					return false;
				}
				const int32 PTSamples = bPT ? PathTracerSamples() : -1;
				const bool bPTConverged = PTSamples < 0 ? RunFrames >= CaptureSPP + 12 : PTSamples >= CaptureSPP;
				const bool bReady = bOrbit || (bPT ? (bPTConverged && RunTime > 1.5 && RunFrames > 8) : (RunTime > 3.0 && RunFrames > 30));
				if (!bReady)
				{
					return false;
				}
				TArray<FColor> Px;
				FIntPoint Size;
				const FString Name = Shot.Cam.Name.ToString();
				const FString File = Dir / Name + TEXT(".png");
				const int32 Result = PollCapture(File, Px, Size);
				if (Result == 0)
				{
					return false;
				}
				static IConsoleVariable* SP = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
				TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
				C->SetStringField(TEXT("shot"), Name);
				C->SetStringField(TEXT("kind"), Shot.Kind);
				C->SetStringField(TEXT("mode"), bPT ? TEXT("mode1_pathtracer") : TEXT("mode2_lumen"));
				C->SetStringField(TEXT("file"), File);
				C->SetBoolField(TEXT("ok"), Result > 0);
				C->SetNumberField(TEXT("width"), Size.X);
				C->SetNumberField(TEXT("height"), Size.Y);
				C->SetNumberField(TEXT("frames_after_pause"), RunFrames);
				C->SetNumberField(TEXT("seconds_after_pause"), RunTime);
				C->SetNumberField(TEXT("pt_samples"), PTSamples);
				C->SetNumberField(TEXT("screen_percentage"), SP ? SP->GetFloat() : -1.f);
				C->SetNumberField(TEXT("ev100"), Metrics->HasField(TEXT("ev100_") + Name) ? Metrics->GetNumberField(TEXT("ev100_") + Name) : 0.0);
				AuditCaptures.Add(C);
				Record(1, Key, Result > 0, FString::Printf(TEXT("%s %dx%d, %.0f frames / %.1f s after pause%s"), *File, Size.X, Size.Y, RunFrames, RunTime,
					bPT ? *FString::Printf(TEXT(", %d spp"), PTSamples) : TEXT("")));
				return true;
			});
			for (const FString& Viz : VizModes)
			{
				if (bPT)
				{
					break;
				}
				const FString VKey = Key + TEXT("_viz") + Viz;
				AddStep(VKey, 60.f, [this, Viz, VKey]()
				{
					if (APlayerController* P = PC())
					{
						P->SetPause(false);
					}
					SetCVar(TEXT("r.Lumen.Visualize"), Viz);
					Metrics->SetNumberField(TEXT("capture_start_frame_") + VKey, (double)GFrameCounter);
				}, [this, Name, Viz, VKey, VTag = Key.Contains(TEXT("@")) ? Key.Mid(Key.Find(TEXT("@"))) : FString()](float T)
				{
					if (T < 2.f || (double)GFrameCounter - Metrics->GetNumberField(TEXT("capture_start_frame_") + VKey) < 30.0)
					{
						return false;
					}
					TArray<FColor> Px;
					FIntPoint Size;
					const FString File = FString::Printf(TEXT("Diagnostics/LumenViz/%s%s_viz%s.png"), *Name, *VTag, *Viz);
					const int32 Result = PollCapture(File, Px, Size);
					if (Result == 0)
					{
						return false;
					}
					SetCVar(TEXT("r.Lumen.Visualize"), TEXT("0"));
					Record(1, VKey, Result > 0, File);
					return true;
				});
			}
		}
	}

	AddStep(TEXT("gfx_finish"), 5.f, [this]()
	{
		SetCVar(TEXT("r.PathTracing.InvalidateOnMaterialParameterChange"), TEXT("1"));
		SetCVar(TEXT("r.RayTracing.NonBlockingPipelineCreation"), TEXT("1"));
		TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
		R->SetStringField(TEXT("rhi"), GDynamicRHI ? GDynamicRHI->GetName() : TEXT("none"));
		R->SetStringField(TEXT("adapter"), GRHIAdapterName);
		R->SetNumberField(TEXT("pt_spp"), CaptureSPP);
		TArray<TSharedPtr<FJsonValue>> Arr;
		for (const TSharedPtr<FJsonObject>& C : AuditCaptures)
		{
			Arr.Add(MakeShared<FJsonValueObject>(C));
		}
		R->SetArrayField(TEXT("captures"), Arr);
		FString Json;
		TSharedRef<TJsonWriter<>> W = TJsonWriterFactory<>::Create(&Json);
		FJsonSerializer::Serialize(R.ToSharedRef(), W);
		FFileHelper::SaveStringToFile(Json, *(OutDir / TEXT("captures.json")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		for (ACatCharacter* C : AllCats())
		{
			C->EndAuditPose();
			C->SetActorHiddenInGame(false);
			if (ACatAIController* AI = Cast<ACatAIController>(C->GetController()))
			{
				AI->bHoldForScript = false;
			}
		}
		if (APlayerController* P = PC())
		{
			P->SetPause(false);
			if (ACatCharacter* C = PlayerCat())
			{
				P->SetViewTarget(C);
			}
		}
		if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
		{
			G->ApplyMode(ECatRenderMode::LumenHWRT);
		}
		ShowHUD(true);
	}, [](float) { return true; });
}
