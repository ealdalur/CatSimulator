#include "CatSelectionSubsystem.h"
#include "CatCharacter.h"
#include "CatAIController.h"
#include "CatEventSubsystem.h"
#include "CatFxSynthComponents.h"
#include "CatLoadingSubsystem.h"
#include "CineCameraActor.h"
#include "CineCameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

ACatSelectionStage::ACatSelectionStage()
{
	PrimaryActorTick.bCanEverTick = false;
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	Music = CreateDefaultSubobject<UCatMusicSynthComponent>(TEXT("Music"));
	Music->SetupAttachment(Root);
	Music->MakeNonSpatial();
}

bool ACatSelectionStage::ResolveLineup(TArray<FTransform>& OutSlots, FTransform& OutCamera)
{
	UWorld* W = GetWorld();
	// complex traces: thin props (posts, lamp stems, chair legs) often fall between their simple hulls
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatStage), true, this);
	for (TActorIterator<ACatCharacter> It(W); It; ++It)
	{
		Q.AddIgnoredActor(*It); // the cats may be standing anywhere when the stage is resolved
	}
	const FVector Anchor = GetActorLocation();
	const float BaseYaw = GetActorRotation().Yaw;
	const float HalfHeight = 13.f; // ACatCharacter capsule
	const float HFov = 2.f * FMath::Atan(0.5f * SensorWidth / FocalLength);
	// frame the outer cats plus their dance room, with 12% breathing space
	const float NeedWidth = 2.f * Spacing + 2.f * (DanceRadius + 12.f);
	const float Dist = FMath::Max(CameraDistance, 0.5f * NeedWidth / FMath::Tan(0.5f * HFov) * 1.12f);

	auto Trace = [&](const FVector& A, const FVector& B, FHitResult& H) { return W->LineTraceSingleByChannel(H, A, B, ECC_Visibility, Q); };

	float BestScore = -BIG_NUMBER;
	float BestR = -1.f;
	int32 NFloorA = 0, NFloorB = 0, NBody = 0, NOver = 0; // which lineup test failed
	int32 NCentre = 0, NLineup = 0, NCamera = 0, NCatSight = 0, NFrame = 0, NOk = 0; // rejection stats for the log
	int32 NOutdoor = 0;
	// the stage is an interior shot: a roof/ceiling within 4.5 m above the lineup and above the camera
	auto Indoors = [&](const FVector& P) { FHitResult H; return Trace(P + FVector(0, 0, 130.f), P + FVector(0, 0, 450.f), H); };
	for (float R = 0.f; R <= SearchRadius; R += 20.f)
	{
		if (BestR >= 0.f && R > BestR + 120.f)
		{
			break; // a good spot was found nearer the anchor; farther ones only win on a much deeper background
		}
		const int32 NumAround = R <= 0.f ? 1 : FMath::Max(6, (int32)(TWO_PI * R / 30.f));
		for (int32 A = 0; A < NumAround; ++A)
		{
			const float Ang = TWO_PI * A / NumAround;
			const FVector Probe(Anchor.X + R * FMath::Cos(Ang), Anchor.Y + R * FMath::Sin(Ang), Anchor.Z);
			FHitResult CH;
			if (!Trace(Probe + FVector(0, 0, 60.f), Probe - FVector(0, 0, 200.f), CH) || CH.ImpactNormal.Z < 0.97f)
			{
				continue;
			}
			const FVector Center = CH.ImpactPoint;
			++NCentre;
			if (bRequireIndoors && !Indoors(Center))
			{
				++NOutdoor;
				continue;
			}
			for (int32 YawStep = 0; YawStep < 8; ++YawStep)
			{
				const int32 K = (YawStep + 1) / 2 * (YawStep % 2 ? 1 : -1); // 0, +1, -1, +2, -2, ...
				const float Yaw = BaseYaw + K * 45.f; // direction the cats face (toward the camera)
				const FVector Facing = FRotator(0.f, Yaw, 0.f).Vector();
				const FVector Lateral = FVector::CrossProduct(FVector::UpVector, Facing); // camera's left -> right
				TArray<FTransform> Slots;
				bool bOk = true;
				for (int32 S = 0; S < 3 && bOk; ++S)
				{
					// Cheezit on screen-left: from the camera (looking -Facing) screen-left is +Lateral
					const FVector P = Center + Lateral * (Spacing * (1 - S));
					FHitResult Hit;
					bOk = Trace(P + FVector(0, 0, 60.f), P - FVector(0, 0, 40.f), Hit) && Hit.ImpactNormal.Z > 0.97f &&
						FMath::Abs(Hit.ImpactPoint.Z - Center.Z) <= 2.5f; // one floor level: nobody stands on a step or a rug edge
					if (!bOk)
					{
						++NFloorA;
						break;
					}
					// the whole dance footprint must be the same flat floor
					for (int32 E = 0; E < 8 && bOk; ++E)
					{
						const FVector Q2 = Hit.ImpactPoint + FRotator(0.f, E * 45.f, 0.f).Vector() * DanceRadius;
						FHitResult EH;
						bOk = Trace(Q2 + FVector(0, 0, 40.f), Q2 - FVector(0, 0, 20.f), EH) && FMath::Abs(EH.ImpactPoint.Z - Hit.ImpactPoint.Z) <= 2.5f;
					}
					if (!bOk)
					{
						++NFloorB;
						break;
					}
					// clear dance volume from 6 cm above the floor (a capsule's half height must be >= its radius, or it
					// degenerates to a sphere that touches the floor and always reports a block)
					const float BodyHalf = DanceRadius + 12.f;
					const FVector Body = Hit.ImpactPoint + FVector(0, 0, 6.f + BodyHalf);
					if (W->OverlapBlockingTestByChannel(Body, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeCapsule(DanceRadius, BodyHalf), Q))
					{
						++NBody;
						bOk = false;
						break;
					}
					// open sky above each cat up to 1.2 m (no table, glass top or shelf over a dancing cat)
					FHitResult Over;
					if (Trace(Hit.ImpactPoint + FVector(0, 0, 3.f), Hit.ImpactPoint + FVector(0, 0, 120.f), Over))
					{
						++NOver;
						bOk = false;
						break;
					}
					Slots.Add(FTransform(FRotator(0.f, Yaw, 0.f), Hit.ImpactPoint + FVector(0, 0, HalfHeight)));
				}
				if (!bOk)
				{
					++NLineup;
					continue;
				}
				const FVector Cam = Center + Facing * Dist + FVector(0, 0, CameraHeight);
				FHitResult Under;
				if (W->OverlapBlockingTestByChannel(Cam, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(18.f), Q) ||
					!Trace(Cam, Cam - FVector(0, 0, CameraHeight + 15.f), Under) || FMath::Abs(Under.ImpactPoint.Z - Center.Z) > 6.f)
				{
					++NCamera;
					continue; // the camera must hover over the same floor (not over a sofa, not through a wall)
				}
				if (bRequireIndoors && !Indoors(Cam))
				{
					++NOutdoor;
					continue;
				}
				const FVector LookAt = Center + FVector(0, 0, 18.f);
				const FRotator CamRot = (LookAt - Cam).Rotation();
				const FVector Fwd = CamRot.Vector();
				const FVector Right = FRotationMatrix(CamRot).GetUnitAxis(EAxis::Y);
				const FVector Up = FRotationMatrix(CamRot).GetUnitAxis(EAxis::Z);
				// every cat visible (feet, body, ears) and nothing but floor in front of the lineup
				bool bSight = true;
				for (const FTransform& T : Slots)
				{
					for (float Z : { -8.f, 8.f, 26.f })
					{
						FHitResult H;
						const FVector Tgt = T.GetLocation() + FVector(0, 0, Z);
						if (Trace(Cam, Tgt + (Cam - Tgt).GetSafeNormal() * 12.f, H))
						{
							bSight = false;
						}
					}
				}
				if (!bSight)
				{
					++NCatSight;
					continue;
				}
				const float TanH = FMath::Tan(0.5f * HFov);
				const float TanV = TanH * 0.75f; // 4:3 is the tallest supported frame
				double Depth = 0.0;
				int32 NDepth = 0;
				// dense enough that a thin out-of-focus post (~5% of the frame) cannot slip between rays
				constexpr int32 NX = 17, NY = 13;
				for (int32 IX = 0; IX < NX && bSight; ++IX)
				{
					for (int32 IY = 0; IY < NY && bSight; ++IY)
					{
						const FVector D = (Fwd + Right * (TanH * (2.f * IX / (NX - 1) - 1.f)) + Up * (TanV * (2.f * IY / (NY - 1) - 1.f))).GetSafeNormal();
						FHitResult H;
						const bool bHit = Trace(Cam, Cam + D * 2000.f, H);
						const bool bFloor = H.ImpactNormal.Z > 0.9f && FMath::Abs(H.ImpactPoint.Z - Center.Z) < 3.f;
						// anything clearly in front of the lineup blocks (posts, table frames, toys); furniture level with or
						// behind the cats at the frame edges is scenery
						if (bHit && H.Distance < Dist * 0.85f && !bFloor)
						{
							bSight = false;
						}
						if (IY >= NY / 2)
						{
							// capped: the room behind the cats counts, open sky through a door does not out-score it
							Depth += FMath::Min(bHit ? H.Distance : 2000.f, 900.f);
							++NDepth;
						}
					}
				}
				if (!bSight)
				{
					++NFrame;
					continue;
				}
				++NOk;
				// prefer a deep, open background (the room behind the cats), near the anchor, in the authored direction
				const float Score = (float)(Depth / FMath::Max(1, NDepth)) - 0.8f * R - YawPenalty * FMath::Abs(K);
				if (Score > BestScore)
				{
					BestScore = Score;
					BestR = BestR < 0.f ? R : BestR;
					OutSlots = Slots;
					OutCamera = FTransform(CamRot, Cam);
				}
			}
		}
	}
	if (BestR >= 0.f)
	{
		ResolvedDistance = Dist;
		UE_LOG(LogCatSim, Log, TEXT("Selection lineup: centre %s camera %s yaw %.0f (radius %.0f, score %.0f; %d clear of %d floor probes)"),
			*OutSlots[1].GetLocation().ToCompactString(), *OutCamera.GetLocation().ToCompactString(), OutCamera.Rotator().Yaw, BestR, BestScore, NOk, NCentre);
		return true;
	}
	UE_LOG(LogCatSim, Warning, TEXT("Selection lineup: no clear spot within %.0f cm of the stage; using the anchor (probes %d, rejected: outdoor %d lineup %d [floor %d, footprint %d, body %d, overhead %d] camera %d cat-sight %d frame %d)"),
		SearchRadius, NCentre, NOutdoor, NLineup, NFloorA, NFloorB, NBody, NOver, NCamera, NCatSight, NFrame);
	// fallback: right here
	const FVector Facing = GetActorForwardVector();
	const FVector Lateral = FVector::CrossProduct(FVector::UpVector, Facing);
	OutSlots.Reset();
	for (int32 S = 0; S < 3; ++S)
	{
		OutSlots.Add(FTransform(FRotator(0.f, BaseYaw, 0.f), FVector(Anchor.X, Anchor.Y, Anchor.Z + HalfHeight) + Lateral * (Spacing * (1 - S))));
	}
	const FVector Cam = Anchor + Facing * Dist + FVector(0, 0, CameraHeight);
	OutCamera = FTransform((Anchor + FVector(0, 0, 18.f) - Cam).Rotation(), Cam);
	ResolvedDistance = Dist;
	return false;
}

UCatSelectionSubsystem* UCatSelectionSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UCatSelectionSubsystem>() : nullptr;
}

void UCatSelectionSubsystem::GatherCats()
{
	Cats.Reset();
	TArray<ACatCharacter*> Found;
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		Found.Add(*It);
	}
	Found.Sort([](const ACatCharacter& A, const ACatCharacter& B) { return (uint8)A.CatId < (uint8)B.CatId; });
	for (ACatCharacter* C : Found)
	{
		Cats.Add(C);
	}
}

ACatCharacter* UCatSelectionSubsystem::GetCat(int32 Index) const
{
	return Cats.IsValidIndex(Index) ? Cats[Index].Get() : nullptr;
}

void UCatSelectionSubsystem::BeginSelection(APlayerController* PC, bool bBlendCamera)
{
	UWorld* W = GetWorld();
	GatherCats();
	if (Cats.Num() == 0 || !PC)
	{
		return;
	}
	if (!Stage.IsValid())
	{
		for (TActorIterator<ACatSelectionStage> It(W); It; ++It)
		{
			Stage = *It;
			break;
		}
		if (!Stage.IsValid())
		{
			Stage = W->SpawnActor<ACatSelectionStage>(ACatSelectionStage::StaticClass(), FTransform(FRotator::ZeroRotator, FVector(900.f, -820.f, 12.f)));
		}
	}
	TArray<FTransform> Slots;
	FTransform CamT;
	Stage->ResolveLineup(Slots, CamT);
	if (!Camera.IsValid())
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Camera = W->SpawnActor<ACineCameraActor>(ACineCameraActor::StaticClass(), CamT, P);
	}
	Camera->SetActorTransform(CamT);
	if (UCineCameraComponent* CC = Camera->GetCineCameraComponent())
	{
		// Horizontal FOV is what the lineup was framed for: no letterboxing, any window aspect.
		CC->Filmback.SensorWidth = Stage->SensorWidth;
		CC->Filmback.SensorHeight = Stage->SensorWidth * 0.75f;
		CC->SetConstraintAspectRatio(false);
		CC->CurrentFocalLength = Stage->FocalLength;
		CC->CurrentAperture = 2.8f;
		CC->FocusSettings.FocusMethod = ECameraFocusMethod::Manual;
		CC->FocusSettings.ManualFocusDistance = Stage->GetResolvedCameraDistance();
		CC->PostProcessBlendWeight = 1.f;
		CC->PostProcessSettings.bOverride_DepthOfFieldFstop = true;
		CC->PostProcessSettings.DepthOfFieldFstop = 2.8f;
	}

	// take every cat off its controller and seat it on the rug
	if (PC->GetPawn())
	{
		PC->UnPossess();
	}
	for (int32 I = 0; I < Cats.Num(); ++I)
	{
		ACatCharacter* C = Cats[I].Get();
		if (!C) continue;
		if (AController* Ctrl = C->GetController())
		{
			Ctrl->UnPossess();
			if (Ctrl != PC)
			{
				Ctrl->Destroy();
			}
		}
		C->SelectionTransform = Slots.IsValidIndex(I) ? Slots[I] : C->GetActorTransform();
		C->StageForSelection();
	}
	PC->bAutoManageActiveCameraTarget = false;
	PC->SetViewTargetWithBlend(Camera.Get(), bBlendCamera ? 0.85f : 0.f, VTBlend_Cubic);
	FInputModeGameAndUI Mode;
	Mode.SetHideCursorDuringCapture(false);
	Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	PC->SetInputMode(Mode);
	PC->SetShowMouseCursor(true);
	PC->bEnableMouseOverEvents = true;
	// the selection music belongs to the selection screen: not while the loading overlay still covers it
	bMusicPending = true;
	bActive = true;
	UpdateMusic();
	BeginTime = W->GetTimeSeconds();
	Focus = -1;
	SetFocus(1);
}

void UCatSelectionSubsystem::UpdateMusic()
{
	if (bActive && bMusicPending && Stage.IsValid() && !UCatLoadingSubsystem::IsLoading(this))
	{
		bMusicPending = false;
		Stage->Music->SetGroove(ECatGroove::SelectionFunk, 0.7f);
		UE_LOG(LogCatSim, Log, TEXT("Selection: music started"));
	}
}

void UCatSelectionSubsystem::EndSelection()
{
	bActive = false;
	bMusicPending = false;
	if (Stage.IsValid())
	{
		Stage->Music->SetGroove(ECatGroove::None, 0.f);
	}
}

void UCatSelectionSubsystem::SetFocus(int32 Index)
{
	if (!bActive || !Cats.IsValidIndex(Index) || Index == Focus)
	{
		return;
	}
	if (ACatCharacter* Old = GetCat(Focus))
	{
		Old->SetSelectionFocused(false); // 0.25 s back to Idle_Sit
	}
	Focus = Index;
	if (ACatCharacter* New = GetCat(Focus))
	{
		New->SetSelectionFocused(true); // 0.18 s into signature dance
	}
}

void UCatSelectionSubsystem::FocusNext()
{
	SetFocus((Focus + 1) % FMath::Max(1, Cats.Num()));
}

void UCatSelectionSubsystem::FocusPrev()
{
	SetFocus((Focus + Cats.Num() - 1) % FMath::Max(1, Cats.Num()));
}

void UCatSelectionSubsystem::UpdateHover(APlayerController* PC)
{
	if (!bActive || !PC)
	{
		return;
	}
	float MX, MY;
	if (!PC->GetMousePosition(MX, MY))
	{
		return;
	}
	const FVector2D Mouse(MX, MY);
	if (Mouse.Equals(LastMouse, 0.5f))
	{
		return; // only a moving cursor steals focus from the keyboard
	}
	LastMouse = Mouse;
	FVector Origin, Dir;
	if (!PC->DeprojectScreenPositionToWorld(MX, MY, Origin, Dir))
	{
		return;
	}
	int32 Best = -1;
	float BestAlong = TNumericLimits<float>::Max();
	for (int32 I = 0; I < Cats.Num(); ++I)
	{
		const ACatCharacter* C = GetCat(I);
		if (!C) continue;
		const FBoxSphereBounds B = C->GetMesh()->Bounds;
		const FVector ToC = B.Origin - Origin;
		const float Along = FVector::DotProduct(ToC, Dir);
		if (Along <= 0.f) continue;
		const float Perp = (ToC - Dir * Along).Size();
		if (Perp < FMath::Max(14.f, B.SphereRadius * 0.7f) && Along < BestAlong)
		{
			BestAlong = Along;
			Best = I;
		}
	}
	if (Best >= 0)
	{
		SetFocus(Best);
	}
}

void UCatSelectionSubsystem::Confirm(APlayerController* PC, int32 Index)
{
	if (!bActive || !PC || (Index < 0 && GetWorld()->GetTimeSeconds() - BeginTime < 0.4))
	{
		return; // the key that left the attract mode must not also pick a cat
	}
	const int32 Pick = Index >= 0 ? Index : Focus;
	ACatCharacter* Chosen = GetCat(Pick);
	if (!Chosen)
	{
		return;
	}
	Chosen->PlayVoice(ECatVoice::Chirp, 1.f);
	Chosen->PlayVoice(ECatVoice::Meow, 0.8f);
	EndSelection();
	UWorld* W = GetWorld();
	for (int32 I = 0; I < Cats.Num(); ++I)
	{
		ACatCharacter* C = GetCat(I);
		if (!C) continue;
		C->LeaveSelectionStage();
		if (C == Chosen)
		{
			continue;
		}
		if (!Cast<ACatAIController>(C->GetController()))
		{
			FActorSpawnParameters P;
			P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			if (ACatAIController* AI = W->SpawnActor<ACatAIController>(ACatAIController::StaticClass(), C->GetActorTransform(), P))
			{
				AI->Possess(C);
			}
		}
	}
	PC->bAutoManageActiveCameraTarget = false;
	PC->Possess(Chosen);
	PC->SetControlRotation(FRotator(-12.f, Chosen->GetActorRotation().Yaw, 0.f));
	PC->SetViewTargetWithBlend(Chosen, 0.85f, VTBlend_Cubic);
	PC->SetInputMode(FInputModeGameOnly());
	PC->SetShowMouseCursor(false);
	LastChosen = Chosen->CatId;
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->Toast(FText::FromString(FString::Printf(TEXT("You are %s"), CatClips::CatDisplayName(Chosen->CatId))), 2.5f);
	}
}
