#include "CatHitchProbe.h"
#include "CatAudioSubsystem.h"
#include "CatDemoSubsystem.h"
#include "CatCharacter.h"
#include "CatEventSubsystem.h"
#include "CatLoadingSubsystem.h"
#include "CatSelectionSubsystem.h"
#include "CatTypes.h"
#include "DynamicRHI.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "FurTuftBurst.h"
#include "GameFramework/PlayerController.h"
#include "InteractableDoor.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NavigationSystem.h"
#include "RenderTimer.h"
#include "SwattableProp.h"
#include "UnrealClient.h"
#include "Misc/Paths.h"
#include "Engine/Engine.h"

namespace CatHitch
{
	constexpr float SettleSeconds = 1.5f;
	constexpr float BaselineSeconds = 1.0f;
	constexpr float AfterSeconds = 1.5f;
}

bool UCatHitchProbe::ShouldCreateSubsystem(UObject* Outer) const
{
	return FParse::Param(FCommandLine::Get(), TEXT("CatHitchProbe")) && Super::ShouldCreateSubsystem(Outer);
}

void UCatHitchProbe::FWindow::Add(float Dt)
{
	MaxFrame = FMath::Max(MaxFrame, Dt * 1000.f);
	MaxGame = FMath::Max(MaxGame, (float)FPlatformTime::ToMilliseconds(GGameThreadTime));
	MaxRender = FMath::Max(MaxRender, (float)FPlatformTime::ToMilliseconds(GRenderThreadTime));
	MaxGpu = FMath::Max(MaxGpu, (float)FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
	++Frames;
}

void UCatHitchProbe::PlaceNear(AActor* Target)
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	ACatCharacter* Cat = PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
	if (!Cat || !Target)
	{
		return;
	}
	FVector Origin, Extent;
	Target->GetActorBounds(true, Origin, Extent);
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatHitchProbe), true, Cat);
	for (float Dist : { 110.f, 160.f, 220.f })
	{
		for (int32 A = 0; A < 12; ++A)
		{
			const FVector Dir = FRotator(0.f, A * 30.f, 0.f).Vector();
			FNavLocation NL;
			if (!Nav || !Nav->ProjectPointToNavigation(Origin + Dir * Dist, NL, FVector(40.f, 40.f, 250.f)))
			{
				continue;
			}
			const FVector Eye = NL.Location + FVector(0, 0, 40.f);
			FHitResult H;
			GetWorld()->LineTraceSingleByChannel(H, Eye, Origin, ECC_Visibility, Q);
			if (H.bBlockingHit && H.GetActor() != Target)
			{
				continue;
			}
			Cat->SetActorLocation(NL.Location + FVector(0, 0, 16.f), false, nullptr, ETeleportType::TeleportPhysics);
			const FRotator Look = (Origin - Eye).Rotation();
			Cat->SetActorRotation(FRotator(0.f, Look.Yaw, 0.f));
			PC->SetControlRotation(FRotator(-15.f, Look.Yaw, 0.f));
			return;
		}
	}
	UE_LOG(LogCatSim, Warning, TEXT("Hitch probe: no clear spot near %s"), *Target->GetName());
}

void UCatHitchProbe::BuildEvents()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W->GetFirstPlayerController();
	ACatCharacter* Cat = PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
	if (!Cat)
	{
		return;
	}
	TWeakObjectPtr<ACatCharacter> WCat(Cat);
	// props: one per impact material, nearest to the player first
	TArray<ASwattableProp*> Props;
	for (TActorIterator<ASwattableProp> It(W); It; ++It)
	{
		Props.Add(*It);
	}
	Props.Sort([&](const ASwattableProp& A, const ASwattableProp& B)
	{
		return FVector::DistSquared(A.GetActorLocation(), Cat->GetActorLocation()) < FVector::DistSquared(B.GetActorLocation(), Cat->GetActorLocation());
	});
	TSet<ECatImpactMaterial> Seen;
	for (ASwattableProp* P : Props)
	{
		if (Seen.Contains(P->ImpactMaterial) || Seen.Num() >= 4)
		{
			continue;
		}
		Seen.Add(P->ImpactMaterial);
		TWeakObjectPtr<ASwattableProp> WP(P);
		auto Swipe = [WP, WCat]()
		{
			if (WP.IsValid() && WCat.IsValid())
			{
				const FVector Dir = (WP->GetActorLocation() - WCat->GetActorLocation()).GetSafeNormal2D();
				WP->HandlePawSwipe(WCat.Get(), WP->GetActorLocation() - Dir * 5.f, Dir);
			}
		};
		Events.Add({ FString::Printf(TEXT("prop %s (%s) first swipe"), *P->PropId.ToString(), *P->Category.ToString()), P, Swipe });
		Events.Add({ FString::Printf(TEXT("prop %s reset + second swipe"), *P->PropId.ToString()), P, [WP, Swipe]() { if (WP.IsValid()) { WP->ResetToRest(); } Swipe(); } });
	}
	// doors: first of each type, then a second hinged one
	TMap<ECatDoorType, int32> Count;
	for (TActorIterator<AInteractableDoor> It(W); It; ++It)
	{
		AInteractableDoor* D = *It;
		int32& N = Count.FindOrAdd(D->DoorType);
		if (N >= (D->DoorType == ECatDoorType::Hinged ? 2 : 1))
		{
			continue;
		}
		++N;
		TWeakObjectPtr<AInteractableDoor> WD(D);
		auto Toggle = [WD, WCat]() { if (WD.IsValid() && WCat.IsValid()) { WD->HandlePawSwipe(WCat.Get(), WD->Leaf->Bounds.Origin, FVector::ForwardVector); } };
		Events.Add({ FString::Printf(TEXT("door %s (type %d) open"), *D->DoorId.ToString(), (int32)D->DoorType), D, Toggle });
		Events.Add({ FString::Printf(TEXT("door %s close"), *D->DoorId.ToString()), D, Toggle });
	}
	// fur tufts (fights), twice
	for (int32 K = 0; K < 2; ++K)
	{
		Events.Add({ FString::Printf(TEXT("fur tufts #%d"), K + 1), Cat, [WCat]()
		{
			if (WCat.IsValid())
			{
				AFurTuftBurst::Spawn(WCat->GetWorld(), WCat->GetActorLocation() + FVector(0, 0, 12.f), FVector(0, 0, 1.f), WCat->GetCoatColorA(), WCat->GetCoatColorB(), 12);
			}
		} });
	}
	Events.Add({ TEXT("toast"), Cat, [this]() { if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this)) { Ev->Toast(FText::FromString(TEXT("Hitch probe toast: Cheezit knocked the vase off!"))); } } });
	UE_LOG(LogCatSim, Log, TEXT("Hitch probe: %d events"), Events.Num());
}

void UCatHitchProbe::Tick(float Dt)
{
	Super::Tick(Dt);
	UWorld* W = GetWorld();
	Time += Dt;
	switch (Stage)
	{
	case 0:
		if (!UCatLoadingSubsystem::IsLoading(this) && Time > 3.f)
		{
			UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
			if (S && S->IsActive())
			{
				S->Confirm(W->GetFirstPlayerController(), 1);
				Stage = 1;
				Time = 0.f;
			}
		}
		break;
	case 1:
		if (Time > 3.f)
		{
			BuildEvents();
			// any frame over 32 ms dumps its full stat hierarchy (all threads) to the log
			GHitchThresholdMS = 32.f;
			if (GEngine)
			{
				GEngine->Exec(W, TEXT("t.DumpHitches.AllThreads 1"));
				GEngine->Exec(W, TEXT("stat dumphitches"));
			}
			Stage = 2;
			Index = 0;
			Phase = 0;
			Time = 0.f;
			if (Events.Num() > 0)
			{
				PlaceNear(Events[0].Target.Get());
			}
		}
		break;
	case 2:
	{
		if (!Events.IsValidIndex(Index))
		{
			// house reset: everything the probe knocked over / opened goes back
			int32 Away = 0, Open = 0;
			for (TActorIterator<ASwattableProp> It(W); It; ++It) { Away += It->IsAwayFromRest() ? 1 : 0; }
			for (TActorIterator<AInteractableDoor> It(W); It; ++It) { Open += FMath::IsNearlyEqual(It->GetCurrentOpen(), It->InitialOpen) ? 0 : 1; }
			if (UCatDemoSubsystem* D = UCatDemoSubsystem::Get(this))
			{
				D->ResetHouse();
			}
			Stage = 3;
			Time = 0.f;
			UE_LOG(LogCatSim, Log, TEXT("Hitch probe: before reset %d props away from rest, %d doors off their start pose"), Away, Open);
			break;
		}
		FEvent& E = Events[Index];
		if (Phase == 0 && Time >= CatHitch::SettleSeconds)
		{
			Phase = 1;
			Time = 0.f;
			Base = FWindow();
		}
		else if (Phase == 1)
		{
			Base.Add(Dt);
			if (Time >= CatHitch::BaselineSeconds)
			{
				UE_LOG(LogCatSim, Log, TEXT("Hitch probe: >>> %s"), *E.Name);
				E.Fire();
				Phase = 2;
				Time = 0.f;
				After = FWindow();
			}
		}
		else if (Phase == 2)
		{
			After.Add(Dt);
			if (Time >= 0.3f && Time - Dt < 0.3f && E.Name.StartsWith(TEXT("fur")))
			{
				for (TActorIterator<AFurTuftBurst> It(W); It; ++It)
				{
					UE_LOG(LogCatSim, Log, TEXT("Hitch probe:   %s"), *It->DebugState());
				}
			}
			if (Time >= CatHitch::AfterSeconds)
			{
				UE_LOG(LogCatSim, Log, TEXT("Hitch probe: %-44s worst frame %6.1f ms (game %5.1f render %5.1f gpu %5.1f) | before %5.1f ms (game %5.1f render %5.1f gpu %5.1f)"),
					*E.Name, After.MaxFrame, After.MaxGame, After.MaxRender, After.MaxGpu, Base.MaxFrame, Base.MaxGame, Base.MaxRender, Base.MaxGpu);
				// screenshot outside the measured windows (the read-back itself costs ~200 ms)
				FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / FString::Printf(TEXT("HitchProbe/%02d.png"), Index), false, false);
				++Index;
				Phase = 0;
				Time = 0.f;
				// the "second" / "close" events stay put; others move the cat to their target
				if (Events.IsValidIndex(Index) && Events[Index].Target != E.Target)
				{
					PlaceNear(Events[Index].Target.Get());
				}
			}
		}
		break;
	}
	case 3:
		if (Time > 1.f)
		{
			int32 Away = 0, Open = 0;
			for (TActorIterator<ASwattableProp> It(W); It; ++It) { Away += It->IsAwayFromRest() ? 1 : 0; }
			for (TActorIterator<AInteractableDoor> It(W); It; ++It) { Open += FMath::IsNearlyEqual(It->GetCurrentOpen(), It->InitialOpen) ? 0 : 1; }
			UE_LOG(LogCatSim, Log, TEXT("Hitch probe: after reset %d props away from rest, %d doors off their start pose"), Away, Open);
			UE_LOG(LogCatSim, Log, TEXT("Hitch probe: done"));
			Stage = 4;
		}
		break;
	default:
		break;
	}
}
