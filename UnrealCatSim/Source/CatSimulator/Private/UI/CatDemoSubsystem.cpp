#include "CatDemoSubsystem.h"
#include "CatAIController.h"
#include "CatCharacter.h"
#include "CatCombatComponent.h"
#include "CatEventSubsystem.h"
#include "EasterEggTrigger.h"
#include "InteractableDoor.h"
#include "RoborockVacuum.h"
#include "SwattableProp.h"
#include "CatFxSynthComponents.h"
#include "CatJumpComponent.h"
#include "CatLoadingSubsystem.h"
#include "CatPlayerController.h"
#include "CatSocialComponent.h"
#include "CatTypes.h"
#include "CatWorldData.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "ContentStreaming.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NavigationSystem.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace CatDemo
{
	constexpr float MinShotSeconds = 7.f;
	constexpr float MaxShotSeconds = 10.f;
	// After a cut the screen stays black while the gameplay auto exposure and Lumen's temporal lighting settle on the
	// new view (the cut snaps the exposure to its target; the hold hides the first unconverged Lumen frames), then
	// fades in. The end of every shot fades to black.
	constexpr float BlackHoldSeconds = 0.7f;
	constexpr float FadeInSeconds = 1.2f;
	constexpr float FadeOutSeconds = 0.8f;
	constexpr float ExitFadeSeconds = 0.6f;
	constexpr float ExitHandoffSeconds = 0.75f;
	constexpr float SelectionFadeInSeconds = 1.1f;
	constexpr float IgnoreInputSeconds = 0.6f; // a key still held from the loading screen must not skip the demo
	constexpr float MusicVolume = 0.55f;
	constexpr float CatSpacing = 70.f;

	FText ShotCaption(const FName& Name)
	{
		// Cam_NN_... -> a short location card
		static const TCHAR* Captions[] = {
			TEXT(""),
			TEXT("Front of the House"), TEXT("The Street, Looking West"), TEXT("The Street, Looking East"), TEXT("Backyard Pool"),
			TEXT("Backyard"), TEXT("Under the Pergola"), TEXT("Family Room & Kitchen"), TEXT("Kitchen Window"),
			TEXT("Dining & Living Room"), TEXT("Front Office"), TEXT("Garage"), TEXT("Upstairs Hall"), TEXT("Master Bedroom"),
			TEXT("Master Bedroom Window"), TEXT("Kids' Bedroom"), TEXT("Kids' Bedroom"), TEXT("Foyer"), TEXT("Downstairs Bath"),
			TEXT("Hall Bath"), TEXT("Master Bath"), TEXT("Family Room"), TEXT("Living Room"), TEXT("Dining Room"),
			TEXT("Above the House"), TEXT("Garage Workbench"),
		};
		const FString S = Name.ToString();
		int32 Num = 0;
		if (S.StartsWith(TEXT("Cam_")) && S.Len() > 6)
		{
			Num = FCString::Atoi(*S.Mid(4, 2));
		}
		if (Num > 0 && Num < (int32)UE_ARRAY_COUNT(Captions))
		{
			return FText::FromString(Captions[Num]);
		}
		// fallback: drop "Cam_NN_" and the Int/Ext tag, underscores to spaces
		TArray<FString> Parts;
		S.ParseIntoArray(Parts, TEXT("_"));
		FString Out;
		for (int32 I = 0; I < Parts.Num(); ++I)
		{
			if ((I == 0 && Parts[I] == TEXT("Cam")) || Parts[I].IsNumeric() || Parts[I] == TEXT("Int") || Parts[I] == TEXT("Ext"))
			{
				continue;
			}
			Out += (Out.IsEmpty() ? TEXT("") : TEXT(" ")) + Parts[I];
		}
		return FText::FromString(Out);
	}

	float Smooth(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}
}

// ---------------------------------------------------------------------------------------------
// "Press any key": a Slate pre-processor sees every key / button before the game does and swallows it
// ---------------------------------------------------------------------------------------------
class FCatDemoInput : public IInputProcessor
{
public:
	explicit FCatDemoInput(UCatDemoSubsystem* InOwner) : Owner(InOwner) {}
	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}
	virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& E) override
	{
		const FKey K = E.GetKey();
		const uint32 Code = E.GetKeyCode(); // Windows virtual-key code
		// not "any key": the console key, lone modifiers (Alt+Tab), the Windows / menu keys and the keyboard's
		// volume / media / browser / launch keys (VK 0xA6-0xB7) - turning the music down must not skip the demo
		const bool bIgnore = E.IsRepeat() || !K.IsValid() || K == EKeys::Tilde || K == EKeys::LeftAlt || K == EKeys::RightAlt ||
			K == EKeys::LeftCommand || K == EKeys::RightCommand || (Code >= 0xA6 && Code <= 0xB7) || (Code >= 0x5B && Code <= 0x5D);
		if (bIgnore)
		{
			UE_LOG(LogCatSim, Verbose, TEXT("Demo: ignoring key %s (vk 0x%02X)"), *K.ToString(), Code);
			return false;
		}
		UE_LOG(LogCatSim, Log, TEXT("Demo: key %s (vk 0x%02X)"), *K.ToString(), Code);
		return Fire();
	}
	virtual bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& E) override { return Fire(); }
	virtual bool HandleMouseButtonDoubleClickEvent(FSlateApplication& SlateApp, const FPointerEvent& E) override { return Fire(); }
	virtual const TCHAR* GetDebugName() const override { return TEXT("CatDemoInput"); }

private:
	bool Fire()
	{
		if (UCatDemoSubsystem* O = Owner.Get())
		{
			O->RequestExit();
			return true;
		}
		return false;
	}
	TWeakObjectPtr<UCatDemoSubsystem> Owner;
};

// ---------------------------------------------------------------------------------------------
ACatDemoRig::ACatDemoRig()
{
	PrimaryActorTick.bCanEverTick = false;
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	RootComponent = Camera;
	// horizontal FOV kept at any window aspect; no post-process overrides, so the level's gameplay auto exposure
	// (not the Blender cameras' locked exposure) meters every shot
	Camera->bConstrainAspectRatio = false;
	Camera->PostProcessBlendWeight = 0.f;
	Music = CreateDefaultSubobject<UCatMusicSynthComponent>(TEXT("Music"));
	Music->SetupAttachment(Camera);
	Music->MakeNonSpatial();
	Music->SetStereo();
}

// ---------------------------------------------------------------------------------------------
UCatDemoSubsystem* UCatDemoSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UCatDemoSubsystem>() : nullptr;
}

bool UCatDemoSubsystem::IsEnabled()
{
	return !IsRunningCommandlet() && !FParse::Param(FCommandLine::Get(), TEXT("CatVerify")) && !FParse::Param(FCommandLine::Get(), TEXT("NoCatDemo"));
}

bool UCatDemoSubsystem::IsDemoActive(const UObject* WorldContext)
{
	const UCatDemoSubsystem* D = Get(WorldContext);
	return D && D->IsActive();
}

bool UCatDemoSubsystem::Begin(APlayerController* PC)
{
	UWorld* W = GetWorld();
	const UCatWorldData* WD = UCatWorldData::Get(this);
	if (!IsEnabled() || !PC || !W || !WD || WD->GetCameras().Num() == 0 || !TActorIterator<ACatCharacter>(W))
	{
		return false;
	}
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACatDemoRig* R = W->SpawnActor<ACatDemoRig>(ACatDemoRig::StaticClass(), FTransform::Identity, P);
	if (!R)
	{
		return false;
	}
	Rig = R;
	Player = PC;
	if (PC->GetPawn())
	{
		PC->UnPossess();
	}
	// every cat roams on its own brain during the demo
	for (TActorIterator<ACatCharacter> It(W); It; ++It)
	{
		ACatCharacter* C = *It;
		if (Cast<ACatAIController>(C->GetController()))
		{
			continue;
		}
		if (AController* Old = C->GetController())
		{
			Old->UnPossess();
		}
		C->LeaveSelectionStage();
		if (ACatAIController* AI = W->SpawnActor<ACatAIController>(ACatAIController::StaticClass(), C->GetActorTransform(), P))
		{
			AI->Possess(C);
		}
	}
	PC->bAutoManageActiveCameraTarget = false;
	PC->SetViewTarget(R);
	PC->SetInputMode(FInputModeGameOnly());
	PC->SetShowMouseCursor(false);
	Deck.Reset();
	Shot = -1;
	Phase = EPhase::Loading;
	bFirstShot = true;
	StartShot(true);
	SetCatsHeld(true); // the loading screen may stay up for a while: keep the cats where the first shot sees them
	UE_LOG(LogCatSim, Log, TEXT("Demo: attract mode started (%d camera views)"), WD->GetCameras().Num());
	return true;
}

int32 UCatDemoSubsystem::NextShotIndex()
{
	const UCatWorldData* WD = UCatWorldData::Get(this);
	const int32 N = WD ? WD->GetCameras().Num() : 0;
	if (N <= 0)
	{
		return -1;
	}
	if (Deck.Num() == 0)
	{
		for (int32 I = 0; I < N; ++I)
		{
			Deck.Add(I);
		}
		for (int32 I = N - 1; I > 0; --I)
		{
			Deck.Swap(I, FMath::RandRange(0, I));
		}
		if (N > 1 && Deck.Last() == Shot)
		{
			Deck.Swap(0, N - 1); // never the same view twice in a row across a reshuffle
		}
	}
	return Deck.Pop(EAllowShrinking::No);
}

void UCatDemoSubsystem::StartShot(bool bFirst)
{
	const UCatWorldData* WD = UCatWorldData::Get(this);
	const int32 Idx = NextShotIndex();
	ACatDemoRig* R = Rig.Get();
	if (!WD || Idx < 0 || !R)
	{
		return;
	}
	Shot = Idx;
	BuildMotion(Idx);
	ShotTime = 0.f;
	ShotDuration = FMath::FRandRange(CatDemo::MinShotSeconds, CatDemo::MaxShotSeconds);
	Caption = CatDemo::ShotCaption(WD->GetCameras()[Idx].Name);
	R->Camera->SetFieldOfView(Fov);
	R->SetActorTransform(EvalCamera(0.f), false, nullptr, ETeleportType::TeleportPhysics);
	if (APlayerController* PC = Player.Get())
	{
		if (PC->PlayerCameraManager)
		{
			PC->PlayerCameraManager->SetGameCameraCutThisFrame(); // fresh TSR / Lumen history, exposure snaps to target
		}
	}
	PlaceCats();
	// start streaming the next view's textures while this one plays
	if (Deck.Num() > 0 && WD->GetCameras().IsValidIndex(Deck.Last()))
	{
		IStreamingManager::Get().AddViewLocation(WD->GetCameras()[Deck.Last()].Position, 1.f, false, ShotDuration + 1.f);
	}
}

void UCatDemoSubsystem::BuildMotion(int32 ShotIndex)
{
	const FCatCameraShot& S = UCatWorldData::Get(this)->GetCameras()[ShotIndex];
	UWorld* W = GetWorld();
	BasePos = S.Position;
	BaseRot = FRotationMatrix::MakeFromXZ(S.Forward, S.Up).Rotator();
	Fov = FMath::Clamp(S.HFovDeg, 30.f, 110.f);
	const float Scale = S.bOutdoor ? 1.8f : 1.f;
	const FVector Fwd = BaseRot.Vector();
	const FVector FlatFwd = FVector(Fwd.X, Fwd.Y, 0.f).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	const FVector FlatRight = FVector::CrossProduct(FVector::UpVector, FlatFwd);
	const float Sign = FMath::RandBool() ? 1.f : -1.f;

	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatDemoCam), false);
	for (TActorIterator<ACatCharacter> It(W); It; ++It)
	{
		Q.AddIgnoredActor(*It);
	}
	if (Rig.IsValid())
	{
		Q.AddIgnoredActor(Rig.Get());
	}
	// how far the lens can travel from the Blender camera toward End before touching anything (0..1)
	auto Clearance = [&](const FVector& End) -> float
	{
		FHitResult H;
		if (!W->SweepSingleByChannel(H, BasePos, End, FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(12.f), Q))
		{
			return 1.f;
		}
		return H.bStartPenetrating ? 0.f : H.Time;
	};

	const float Pick = FMath::FRand();
	Move = Pick < 0.26f ? EMove::Dolly : Pick < 0.52f ? EMove::Truck : Pick < 0.8f ? EMove::Orbit : Pick < 0.9f ? EMove::Crane : EMove::Pan;
	MoveAxis = FVector::ZeroVector;
	SweepDeg = 0.f;
	Pivot = BasePos;
	if (Move == EMove::Orbit)
	{
		// orbit the point the camera looks at (what it sees straight ahead), a few degrees, at most ~80 cm of travel
		FHitResult H;
		const float Reach = 1500.f * Scale;
		float Dist = W->LineTraceSingleByChannel(H, BasePos, BasePos + Fwd * Reach, ECC_Visibility, Q) ? H.Distance : 600.f * Scale;
		Dist = FMath::Clamp(Dist, 150.f, Reach);
		Pivot = BasePos + Fwd * Dist;
		const float Radius = FMath::Max(50.f, FVector::Dist2D(BasePos, Pivot));
		SweepDeg = Sign * FMath::Min(FMath::FRandRange(4.f, 8.f), FMath::RadiansToDegrees(80.f * Scale / Radius));
		const FVector Off = BasePos - Pivot;
		const float A = FMath::DegreesToRadians(0.5f * SweepDeg);
		const float C = FMath::Min(Clearance(Pivot + FQuat(FVector::UpVector, A).RotateVector(Off)),
			Clearance(Pivot + FQuat(FVector::UpVector, -A).RotateVector(Off)));
		SweepDeg *= C < 1.f ? 0.8f * C : 1.f;
		if (FMath::Abs(SweepDeg) < 1.5f)
		{
			Move = EMove::Pan;
		}
	}
	else if (Move != EMove::Pan)
	{
		if (Move == EMove::Dolly)
		{
			// mostly a slow push in
			MoveAxis = FlatFwd * FMath::FRandRange(25.f, 55.f) * Scale * (FMath::FRand() < 0.7f ? 1.f : -1.f);
		}
		else if (Move == EMove::Truck)
		{
			MoveAxis = FlatRight * FMath::FRandRange(30.f, 60.f) * Scale * Sign;
		}
		else
		{
			MoveAxis = FVector::UpVector * FMath::FRandRange(15.f, 30.f) * Scale * Sign;
		}
		const float C = FMath::Min(Clearance(BasePos + 0.5f * MoveAxis), Clearance(BasePos - 0.5f * MoveAxis));
		MoveAxis *= C < 1.f ? 0.8f * C : 1.f;
		if (MoveAxis.Size() < 12.f)
		{
			Move = EMove::Pan;
			MoveAxis = FVector::ZeroVector;
		}
	}
	if (Move == EMove::Pan)
	{
		SweepDeg = Sign * FMath::FRandRange(2.5f, 4.f);
	}
}

FTransform UCatDemoSubsystem::EvalCamera(float U) const
{
	// steady drift centred on the authored Blender camera: start at -1/2 of the move, end at +1/2
	const float S = FMath::Clamp(U, 0.f, 1.f) - 0.5f;
	const FQuat Base = BaseRot.Quaternion();
	switch (Move)
	{
	case EMove::Orbit:
	{
		const FQuat Q(FVector::UpVector, FMath::DegreesToRadians(SweepDeg * S));
		return FTransform(Q * Base, Pivot + Q.RotateVector(BasePos - Pivot));
	}
	case EMove::Pan:
		return FTransform(FQuat(FVector::UpVector, FMath::DegreesToRadians(SweepDeg * S)) * Base, BasePos);
	default:
		return FTransform(Base, BasePos + MoveAxis * S);
	}
}

void UCatDemoSubsystem::PlaceCats()
{
	UWorld* W = GetWorld();
	const UCatWorldData* WD = UCatWorldData::Get(this);
	if (!W || !WD || !WD->GetCameras().IsValidIndex(Shot))
	{
		return;
	}
	const FCatCameraShot& S = WD->GetCameras()[Shot];
	TArray<ACatCharacter*> Cats;
	for (TActorIterator<ACatCharacter> It(W); It; ++It)
	{
		Cats.Add(*It);
	}
	for (int32 I = Cats.Num() - 1; I > 0; --I)
	{
		Cats.Swap(I, FMath::RandRange(0, I));
	}
	const float R = FMath::FRand();
	const int32 Want = FMath::Min(Cats.Num(), S.bOutdoor ? (R < 0.5f ? 2 : 1) : (R < 0.45f ? 3 : R < 0.85f ? 2 : 1));
	// window views look out through glass from just inside: start the rays beyond the pane, reach the yard
	const bool bWindow = S.Name.ToString().Contains(TEXT("WinView"));
	const bool bFar = S.bOutdoor || bWindow;
	const float MinDist = bFar ? 150.f : 120.f;
	const float MaxDist = bFar ? 1500.f : 650.f;
	const float Skip = bWindow ? 140.f : 0.f;
	const float NearDist = bFar ? 700.f : 420.f; // spots closer than this read as cats, not specks: tried first

	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatDemoPlace), true);
	for (ACatCharacter* C : Cats)
	{
		Q.AddIgnoredActor(C);
	}
	if (Rig.IsValid())
	{
		Q.AddIgnoredActor(Rig.Get());
	}
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(W);

	// candidate floor spots seen through the lower part of the frame (where cats on the floor read best)
	const FTransform Cam = EvalCamera(0.5f);
	const FVector Eye = Cam.GetLocation();
	const FVector Fwd = Cam.GetUnitAxis(EAxis::X), Right = Cam.GetUnitAxis(EAxis::Y), Up = Cam.GetUnitAxis(EAxis::Z);
	const float TanH = FMath::Tan(FMath::DegreesToRadians(0.5f * Fov));
	const float TanV = TanH * 9.f / 16.f;
	TArray<FVector> Spots;
	TArray<float> SpotDist;
	constexpr int32 NX = 9, NY = 6;
	for (int32 IX = 0; IX < NX; ++IX)
	{
		for (int32 IY = 0; IY < NY; ++IY)
		{
			const float X = FMath::Lerp(-0.62f, 0.62f, IX / float(NX - 1));
			const float Y = FMath::Lerp(-0.82f, -0.05f, IY / float(NY - 1));
			const FVector D = (Fwd + Right * (X * TanH) + Up * (Y * TanV)).GetSafeNormal();
			FHitResult H;
			if (!W->LineTraceSingleByChannel(H, Eye + D * Skip, Eye + D * MaxDist, ECC_Visibility, Q) || H.Distance + Skip < MinDist || H.ImpactNormal.Z < 0.7f)
			{
				continue;
			}
			FNavLocation NL;
			if (!Nav || !Nav->ProjectPointToNavigation(H.ImpactPoint, NL, FVector(40.f, 40.f, 60.f)) || FVector::Dist2D(NL.Location, H.ImpactPoint) > 35.f)
			{
				continue;
			}
			// the floor right under the navmesh point (one level, not a step below)
			FHitResult F;
			if (!W->LineTraceSingleByChannel(F, NL.Location + FVector(0, 0, 50.f), NL.Location - FVector(0, 0, 80.f), ECC_Visibility, Q) ||
				F.ImpactNormal.Z < 0.7f || FMath::Abs(F.ImpactPoint.Z - H.ImpactPoint.Z) > 20.f)
			{
				continue;
			}
			// the cat itself must be in view (nothing between the lens and its back)
			const FVector Body = F.ImpactPoint + FVector(0, 0, 15.f);
			const FVector ToBody = (Body - Eye).GetSafeNormal();
			FHitResult Sight;
			if (W->LineTraceSingleByChannel(Sight, Eye + ToBody * Skip, Body - ToBody * 15.f, ECC_Visibility, Q))
			{
				continue;
			}
			Spots.Add(F.ImpactPoint);
			SpotDist.Add(H.Distance + Skip);
		}
	}
	// random order, near spots first
	TArray<int32> Order;
	for (int32 I = 0; I < Spots.Num(); ++I)
	{
		Order.Add(I);
	}
	for (int32 I = Order.Num() - 1; I > 0; --I)
	{
		Order.Swap(I, FMath::RandRange(0, I));
	}
	Order.StableSort([&](int32 A, int32 B) { return (SpotDist[A] <= NearDist) > (SpotDist[B] <= NearDist); });
	TArray<FVector> Sorted;
	for (int32 I : Order)
	{
		Sorted.Add(Spots[I]);
	}
	Spots = MoveTemp(Sorted);

	const float CamYaw = Cam.Rotator().Yaw;
	TArray<FVector> Used;
	int32 Placed = 0;
	for (ACatCharacter* C : Cats)
	{
		ACatAIController* AI = Cast<ACatAIController>(C->GetController());
		const bool bBusy = (C->CombatComp && C->CombatComp->IsInFight()) || (C->JumpComp && (C->JumpComp->IsJumping() || C->JumpComp->IsMantling()));
		bool bDone = false;
		if (Placed < Want && !bBusy)
		{
			const UCapsuleComponent* Cap = C->GetCapsuleComponent();
			const float Radius = Cap->GetScaledCapsuleRadius(), Half = Cap->GetScaledCapsuleHalfHeight();
			for (const FVector& P : Spots)
			{
				bool bSpaced = true;
				for (const FVector& U : Used)
				{
					bSpaced &= FVector::Dist2D(U, P) >= CatDemo::CatSpacing;
				}
				const FVector Center = P + FVector(0, 0, Half + 2.f);
				if (!bSpaced || W->OverlapBlockingTestByChannel(Center, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(Radius, Half), Q))
				{
					continue;
				}
				// side-on (profile) or three-quarter toward the lens
				const float Yaw = FMath::FRand() < 0.6f
					? CamYaw + (FMath::RandBool() ? 90.f : -90.f) + FMath::FRandRange(-35.f, 35.f)
					: CamYaw + 180.f + FMath::FRandRange(-50.f, 50.f);
				if (C->SocialComp && C->SocialComp->IsBusy())
				{
					C->SocialComp->CancelSocial();
				}
				if (C->IsDancing())
				{
					C->StopDance();
				}
				C->SetMovementLocked(false);
				C->GetCharacterMovement()->StopMovementImmediately();
				C->SetActorLocationAndRotation(Center, FRotator(0.f, Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
				C->ReturnToLocomotion(0.1f);
				if (AI)
				{
					AI->SetLeash(P, bFar ? 400.f : 220.f);
					AI->OnTeleported();
				}
				Used.Add(P);
				++Placed;
				bDone = true;
				break;
			}
		}
		if (!bDone && AI)
		{
			AI->SetLeash(FVector::ZeroVector, 0.f); // not in this shot: roam freely
		}
	}
	UE_LOG(LogCatSim, Log, TEXT("Demo: shot %s (%.1f s, move %d), %d / %d cats placed from %d floor spots"),
		*S.Name.ToString(), ShotDuration, (int32)Move, Placed, Want, Spots.Num());
}

void UCatDemoSubsystem::SetCatsHeld(bool bHeld)
{
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		if (ACatAIController* AI = Cast<ACatAIController>(It->GetController()))
		{
			AI->bHoldForScript = bHeld;
		}
	}
}

void UCatDemoSubsystem::StartRunning()
{
	Phase = EPhase::Running;
	RunTime = 0.f;
	ShotTime = 0.f; // the first view was on screen behind the loading overlay; its move starts now
	SetCatsHeld(false);
	ShowOverlay();
	if (FSlateApplication::IsInitialized() && !Input.IsValid())
	{
		Input = MakeShared<FCatDemoInput>(this);
		FSlateApplication::Get().RegisterInputPreProcessor(Input);
	}
	if (ACatDemoRig* R = Rig.Get())
	{
		R->Music->SetGroove(ECatGroove::Calm, CatDemo::MusicVolume);
	}
	UE_LOG(LogCatSim, Log, TEXT("Demo: running"));
}

float UCatDemoSubsystem::FadeAlpha() const
{
	using namespace CatDemo;
	if (Phase == EPhase::Exiting)
	{
		return FMath::Lerp(ExitFrom, 1.f, Smooth(ExitTime / ExitFadeSeconds));
	}
	if (Phase != EPhase::Running)
	{
		return 0.f;
	}
	float A = 0.f;
	if (!bFirstShot)
	{
		A = ShotTime < BlackHoldSeconds ? 1.f : 1.f - Smooth((ShotTime - BlackHoldSeconds) / FadeInSeconds);
	}
	return FMath::Max(A, Smooth((ShotTime - (ShotDuration - FadeOutSeconds)) / FadeOutSeconds));
}

void UCatDemoSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Phase == EPhase::Off)
	{
		return;
	}
	ACatDemoRig* R = Rig.Get();
	APlayerController* PC = Player.Get();
	if (!R || !PC)
	{
		Finish();
		return;
	}
	if (Phase == EPhase::Loading)
	{
		if (!UCatLoadingSubsystem::IsLoading(this))
		{
			StartRunning();
		}
		return;
	}
	ShotTime += DeltaTime;
	if (Phase == EPhase::Running)
	{
		RunTime += DeltaTime;
		if (ShotTime >= ShotDuration)
		{
			bFirstShot = false;
			StartShot(false);
		}
	}
	else
	{
		ExitTime += DeltaTime;
	}
	R->SetActorTransform(EvalCamera(ShotTime / ShotDuration));
	if (PC->PlayerCameraManager)
	{
		PC->PlayerCameraManager->SetManualCameraFade(FadeAlpha(), FLinearColor::Black, false);
	}
	if (Phase == EPhase::Exiting && ExitTime >= CatDemo::ExitHandoffSeconds)
	{
		Finish();
	}
}

void UCatDemoSubsystem::RequestExit()
{
	if (Phase != EPhase::Running || RunTime < CatDemo::IgnoreInputSeconds)
	{
		return;
	}
	ExitFrom = FadeAlpha();
	Phase = EPhase::Exiting;
	ExitTime = 0.f;
	if (ACatDemoRig* R = Rig.Get())
	{
		R->Music->SetGroove(ECatGroove::None, 0.f, 0.9f);
	}
	UE_LOG(LogCatSim, Log, TEXT("Demo: key pressed after %.1f s, going to cat selection"), RunTime);
}

void UCatDemoSubsystem::Finish()
{
	const bool bHandOff = Phase == EPhase::Exiting;
	Phase = EPhase::Off;
	if (Input.IsValid())
	{
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().UnregisterInputPreProcessor(Input);
		}
		Input.Reset();
	}
	RemoveOverlay();
	SetCatsHeld(false);
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		if (ACatAIController* AI = Cast<ACatAIController>(It->GetController()))
		{
			AI->SetLeash(FVector::ZeroVector, 0.f);
		}
	}
	if (ACatDemoRig* R = Rig.Get())
	{
		R->SetLifeSpan(2.f); // lets the music finish its fade
	}
	if (bHandOff)
	{
		ResetHouse(); // the screen is black: whatever the cats knocked over goes back before the game starts
	}
	if (ACatPlayerController* PC = Cast<ACatPlayerController>(Player.Get()))
	{
		PC->StartSelection(false); // the selection music starts with the selection screen
		if (PC->PlayerCameraManager)
		{
			PC->PlayerCameraManager->SetGameCameraCutThisFrame();
			if (bHandOff)
			{
				PC->PlayerCameraManager->StartCameraFade(1.f, 0.f, CatDemo::SelectionFadeInSeconds, FLinearColor::Black, false, false);
			}
			else
			{
				PC->PlayerCameraManager->StopCameraFade();
			}
		}
	}
}

void UCatDemoSubsystem::ResetHouse()
{
	UWorld* W = GetWorld();
	int32 NumProps = 0, NumDoors = 0;
	for (TActorIterator<ASwattableProp> It(W); It; ++It)
	{
		if (It->IsAwayFromRest())
		{
			It->ResetToRest();
			++NumProps;
		}
	}
	for (TActorIterator<AInteractableDoor> It(W); It; ++It)
	{
		const bool bMoved = It->IsMoving() || !FMath::IsNearlyEqual(It->GetCurrentOpen(), It->InitialOpen);
		It->ResetToInitial();
		NumDoors += bMoved ? 1 : 0;
	}
	for (TActorIterator<ARoborockVacuum> It(W); It; ++It)
	{
		It->ResetToDock();
	}
	for (TActorIterator<AEasterEggTrigger> It(W); It; ++It)
	{
		if (It->IsActive())
		{
			It->Deactivate();
		}
	}
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->NumPropsKnocked = 0;
		Ev->NumFights = 0;
	}
	UE_LOG(LogCatSim, Log, TEXT("Demo: house reset (%d props, %d doors back in place)"), NumProps, NumDoors);
}

void UCatDemoSubsystem::Deinitialize()
{
	if (Input.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().UnregisterInputPreProcessor(Input);
	}
	Input.Reset();
	RemoveOverlay();
	Phase = EPhase::Off;
	Super::Deinitialize();
}

// ---------------------------------------------------------------------------------------------
// Overlay: title (top left), location card (bottom left), pulsing prompt (bottom centre)
// ---------------------------------------------------------------------------------------------
float UCatDemoSubsystem::GetOverlayOpacity() const
{
	if (Phase == EPhase::Exiting)
	{
		return 1.f - CatDemo::Smooth(ExitTime / (0.8f * CatDemo::ExitFadeSeconds));
	}
	return Phase == EPhase::Running ? CatDemo::Smooth((RunTime - 0.4f) / 1.6f) : 0.f;
}

float UCatDemoSubsystem::GetCaptionOpacity() const
{
	// trails the picture: in after the fade-in, out just before the fade-out
	const float Start = bFirstShot ? 0.8f : CatDemo::BlackHoldSeconds + 0.6f * CatDemo::FadeInSeconds;
	const float In = CatDemo::Smooth((ShotTime - Start) / 1.0f);
	const float Out = 1.f - CatDemo::Smooth((ShotTime - (ShotDuration - CatDemo::FadeOutSeconds - 0.7f)) / 0.6f);
	return 0.7f * GetOverlayOpacity() * FMath::Min(In, Out);
}

float UCatDemoSubsystem::GetPromptOpacity() const
{
	// a slow breath (~3.4 s), never fully gone, never loud
	const float Breath = 0.5f + 0.5f * FMath::Cos(UE_TWO_PI * FMath::Max(0.f, RunTime - 1.f) / 3.4f);
	return GetOverlayOpacity() * FMath::Lerp(0.28f, 0.78f, Breath);
}

void UCatDemoSubsystem::ShowOverlay()
{
	UWorld* W = GetWorld();
	UGameViewportClient* VC = W ? W->GetGameViewport() : nullptr;
	if (!VC || Overlay.IsValid())
	{
		return;
	}
	TWeakObjectPtr<UCatDemoSubsystem> Self(this);
	auto Tint = [Self](float (UCatDemoSubsystem::*Fn)() const, float Base)
	{
		return TAttribute<FSlateColor>::CreateLambda([Self, Fn, Base]()
		{
			const float A = Self.IsValid() ? (Self.Get()->*Fn)() : 0.f;
			return FSlateColor(FLinearColor(Base, Base * 0.98f, Base * 0.94f, A));
		});
	};
	auto Shadow = [Self](float (UCatDemoSubsystem::*Fn)() const)
	{
		return TAttribute<FLinearColor>::CreateLambda([Self, Fn]()
		{
			const float A = Self.IsValid() ? (Self.Get()->*Fn)() : 0.f;
			return FLinearColor(0.f, 0.f, 0.f, 0.55f * A);
		});
	};
	FSlateFontInfo Title = FCoreStyle::GetDefaultFontStyle("Bold", 17);
	Title.LetterSpacing = 420;
	FSlateFontInfo Card = FCoreStyle::GetDefaultFontStyle("Light", 17);
	Card.LetterSpacing = 60;
	FSlateFontInfo Prompt = FCoreStyle::GetDefaultFontStyle("Regular", 17);
	Prompt.LetterSpacing = 140;

	Overlay = SNew(SOverlay)
		.Visibility(EVisibility::HitTestInvisible)
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(56.f, 44.f)
		[
			SNew(STextBlock).Text(FText::FromString(TEXT("CAT SIMULATOR"))).Font(Title)
			.ColorAndOpacity(Tint(&UCatDemoSubsystem::GetOverlayOpacity, 0.92f))
			.ShadowOffset(FVector2D(1.f, 1.f)).ShadowColorAndOpacity(Shadow(&UCatDemoSubsystem::GetOverlayOpacity))
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(56.f, 0.f, 0.f, 46.f)
		[
			SNew(STextBlock).Text_Lambda([Self]() { return Self.IsValid() ? Self->GetCaption() : FText::GetEmpty(); }).Font(Card)
			.ColorAndOpacity(Tint(&UCatDemoSubsystem::GetCaptionOpacity, 1.f))
			.ShadowOffset(FVector2D(1.f, 1.f)).ShadowColorAndOpacity(Shadow(&UCatDemoSubsystem::GetCaptionOpacity))
		]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 46.f)
		[
			SNew(STextBlock).Text(FText::FromString(TEXT("Press any key to begin..."))).Font(Prompt)
			.ColorAndOpacity(Tint(&UCatDemoSubsystem::GetPromptOpacity, 1.f))
			.ShadowOffset(FVector2D(1.f, 1.f)).ShadowColorAndOpacity(Shadow(&UCatDemoSubsystem::GetPromptOpacity))
		];
	VC->AddViewportWidgetContent(Overlay.ToSharedRef(), 30); // above the HUD, below the loading overlay
}

void UCatDemoSubsystem::RemoveOverlay()
{
	if (!Overlay.IsValid())
	{
		return;
	}
	UWorld* W = GetWorld();
	if (UGameViewportClient* VC = W ? W->GetGameViewport() : nullptr)
	{
		VC->RemoveViewportWidgetContent(Overlay.ToSharedRef());
	}
	Overlay.Reset();
}
