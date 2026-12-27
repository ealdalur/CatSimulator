#include "CatCollisionProbe.h"
#include "CatAIController.h"
#include "CatBodyClearanceComponent.h"
#include "CatCombatComponent.h"
#include "CatSocialComponent.h"
#include "CatCharacter.h"
#include "CatDemoSubsystem.h"
#include "CatLoadingSubsystem.h"
#include "CatSelectionSubsystem.h"
#include "CatTypes.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "InteractableDoor.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "NavigationSystem.h"
#include "SwattableProp.h"

namespace CatProbe
{
	constexpr float Settle = 0.3f;
	constexpr int32 MaxGlassWalk = 12;
	constexpr int32 MaxGlassJump = 12;
	constexpr int32 MaxWalls = 14;
	constexpr int32 MaxCeilings = 14;
	constexpr int32 MaxUncrouch = 8;
	constexpr float BodyHalfWidth = 7.f; // cat-to-cat overlap: each body as a 7 cm-radius segment from haunches to nose

	/** The world as the cat's capsule sees it, minus swattable props and every cat. */
	void WorldParams(UWorld* W, const ACatCharacter* C, FCollisionQueryParams& Q, FCollisionResponseParams& R)
	{
		C->GetCapsuleComponent()->InitSweepCollisionParams(Q, R);
		R.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
		for (TActorIterator<ACatCharacter> It(W); It; ++It)
		{
			Q.AddIgnoredActor(*It);
		}
	}

	bool IsGlass(const UPrimitiveComponent* Comp)
	{
		const UStaticMeshComponent* S = Cast<UStaticMeshComponent>(Comp);
		if (!S || !S->GetStaticMesh())
		{
			return false;
		}
		if (const AInteractableDoor* D = Cast<AInteractableDoor>(S->GetOwner()))
		{
			return S == D->LeafGlass;
		}
		return S->GetStaticMesh()->GetPathName().Contains(TEXT("/HeroGlass/"));
	}

	/** Nose, head, ear tips, chest and haunches from the animated pose (not from the clearance model). */
	void BodyPoints(const ACatCharacter* C, TArray<TPair<FString, FVector>>& Out)
	{
		const USkeletalMeshComponent* SK = C->GetMesh();
		auto Bone = [SK](const TCHAR* Name, FVector& P)
		{
			if (SK->GetBoneIndex(Name) == INDEX_NONE)
			{
				return false;
			}
			P = SK->GetBoneLocation(Name);
			return true;
		};
		FVector Head, Jaw, Ear, Chest, Pelvis;
		if (!Bone(TEXT("Head"), Head) || !Bone(TEXT("Pelvis"), Pelvis))
		{
			return;
		}
		const FVector Fwd = C->GetActorForwardVector();
		// reference pose: the nose tip is 7.5 cm ahead of the head bone, along head -> jaw; ear tips ~4.5 cm over the ear bones
		const FVector HeadFwd = Bone(TEXT("Jaw"), Jaw) ? (Jaw - Head).GetSafeNormal() : Fwd;
		Out.Add({ TEXT("nose"), Head + HeadFwd * 7.5f });
		Out.Add({ TEXT("head"), Head });
		if (Bone(TEXT("Ear_L"), Ear)) { Out.Add({ TEXT("ear"), Ear + FVector(0.f, 0.f, 4.5f) }); }
		if (Bone(TEXT("Ear_R"), Ear)) { Out.Add({ TEXT("ear"), Ear + FVector(0.f, 0.f, 4.5f) }); }
		if (Bone(TEXT("Chest"), Chest)) { Out.Add({ TEXT("chest"), Chest }); }
		Out.Add({ TEXT("rump"), Pelvis - Fwd * 5.f });
	}

	float BodyDepth(const ACatCharacter* A, const ACatCharacter* B)
	{
		TArray<TPair<FString, FVector>> PA, PB;
		BodyPoints(A, PA);
		BodyPoints(B, PB);
		if (PA.Num() < 2 || PB.Num() < 2)
		{
			return 0.f;
		}
		// first entry is the nose tip, last the back of the haunches: pull both in by the half width so that two cats
		// touching nose to tail measure 0
		auto In = [](const FVector& Tip, const FVector& Other) { return Tip + (Other - Tip).GetSafeNormal() * BodyHalfWidth; };
		FVector X, Y;
		FMath::SegmentDistToSegmentSafe(In(PA[0].Value, PA.Last().Value), In(PA.Last().Value, PA[0].Value),
			In(PB[0].Value, PB.Last().Value), In(PB.Last().Value, PB[0].Value), X, Y);
		return FMath::Max(0.f, 2.f * BodyHalfWidth - (float)FVector::Dist(X, Y));
	}

	/** Walkable floor under XY near Z with room for a standing cat; the feet location. */
	bool FloorAt(UWorld* W, const ACatCharacter* C, const FVector& At, FVector& OutFeet, bool bNeedRoom = true)
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(CatProbeFloor), false);
		FCollisionResponseParams R;
		WorldParams(W, C, Q, R);
		const ECollisionChannel Ch = C->GetCapsuleComponent()->GetCollisionObjectType();
		FHitResult H;
		if (!W->LineTraceSingleByChannel(H, At + FVector(0, 0, 60.f), At - FVector(0, 0, 80.f), Ch, Q, R) || H.ImpactNormal.Z < 0.75f)
		{
			return false;
		}
		OutFeet = H.ImpactPoint;
		return !bNeedRoom || !W->OverlapBlockingTestByChannel(OutFeet + FVector(0, 0, 16.f), FQuat::Identity, Ch, FCollisionShape::MakeCapsule(10.5f, 13.f), Q, R);
	}
}

bool UCatCollisionProbe::ShouldCreateSubsystem(UObject* Outer) const
{
	return FParse::Param(FCommandLine::Get(), TEXT("CatCollisionProbe")) && Super::ShouldCreateSubsystem(Outer);
}

ACatCharacter* UCatCollisionProbe::PlayerCat() const
{
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	return PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
}

ACatCharacter* UCatCollisionProbe::OtherCat() const
{
	const ACatCharacter* P = PlayerCat();
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		if (*It != P)
		{
			return *It;
		}
	}
	return nullptr;
}

void UCatCollisionProbe::PlaceCat(ACatCharacter* C, const FVector& Feet, float Yaw)
{
	if (!C)
	{
		return;
	}
	const float Half = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	C->SetActorLocationAndRotation(Feet + FVector(0, 0, Half + 2.f), FRotator(0.f, Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
	UCharacterMovementComponent* M = C->GetCharacterMovement();
	M->StopMovementImmediately();
	M->SetMovementMode(MOVE_Falling);
	if (APlayerController* PC = Cast<APlayerController>(C->GetController()))
	{
		PC->SetControlRotation(FRotator(-15.f, Yaw, 0.f));
	}
	if (ACatAIController* AI = Cast<ACatAIController>(C->GetController()))
	{
		AI->bHoldForScript = true;
		AI->StopMovement();
		AI->OnTeleported();
	}
}

void UCatCollisionProbe::Park()
{
	const ACatCharacter* P = PlayerCat();
	int32 I = 0;
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		if (*It != P)
		{
			PlaceCat(*It, ParkSpot + FVector(0.f, 150.f * (float)++I, 0.f), 0.f);
		}
	}
}

void UCatCollisionProbe::FindSpots()
{
	UWorld* W = GetWorld();
	ACatCharacter* P = PlayerCat();
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(W);
	if (!P || !Nav)
	{
		return;
	}
	FBox Box(ForceInit);
	for (const FNavigationBounds& B : Nav->GetNavigationBounds())
	{
		Box += B.AreaBox;
	}
	if (!Box.IsValid)
	{
		UE_LOG(LogCatSim, Warning, TEXT("Collision probe: no navigation bounds"));
		return;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatProbeScan), false);
	FCollisionResponseParams R;
	CatProbe::WorldParams(W, P, Q, R);
	const ECollisionChannel Ch = P->GetCapsuleComponent()->GetCollisionObjectType();
	auto Trace = [&](const FVector& A, const FVector& B, FHitResult& H) { return W->LineTraceSingleByChannel(H, A, B, Ch, Q, R) && !H.bStartPenetrating; };

	// floors: every walkable surface on a 1 m grid, top down, with room for a standing cat
	TArray<FVector> Outdoor;
	for (float X = Box.Min.X + 50.f; X < Box.Max.X; X += 100.f)
	{
		for (float Y = Box.Min.Y + 50.f; Y < Box.Max.Y; Y += 100.f)
		{
			float Z = Box.Max.Z;
			for (int32 K = 0; K < 4; ++K)
			{
				FHitResult H;
				if (!Trace(FVector(X, Y, Z), FVector(X, Y, Box.Min.Z), H))
				{
					break;
				}
				Z = H.ImpactPoint.Z - 40.f;
				FNavLocation NL;
				if (H.ImpactNormal.Z < 0.8f || !Nav->ProjectPointToNavigation(H.ImpactPoint, NL, FVector(20.f, 20.f, 30.f)))
				{
					continue;
				}
				const FVector Feet = H.ImpactPoint;
				if (W->OverlapBlockingTestByChannel(Feet + FVector(0, 0, 16.f), FQuat::Identity, Ch, FCollisionShape::MakeCapsule(12.f, 13.f), Q, R))
				{
					continue;
				}
				FHitResult Up;
				if (Trace(Feet + FVector(0, 0, 30.f), Feet + FVector(0, 0, 450.f), Up))
				{
					IndoorFloors.Add(Feet);
					Ceilings.Add({ Feet, (float)(Up.ImpactPoint.Z - Feet.Z) });
				}
				else
				{
					Outdoor.Add(Feet);
				}
			}
		}
	}
	// park the other cats outdoors, as far from the house as the navmesh goes
	FVector Mid = FVector::ZeroVector;
	for (const FVector& F : IndoorFloors)
	{
		Mid += F / (float)FMath::Max(1, IndoorFloors.Num());
	}
	float Best = -1.f;
	for (const FVector& F : Outdoor)
	{
		if (FVector::Dist2D(F, Mid) > Best)
		{
			Best = FVector::Dist2D(F, Mid);
			ParkSpot = F;
		}
	}

	// glass and walls seen from the indoor floors
	TSet<FString> Seen;
	for (const FVector& F : IndoorFloors)
	{
		for (int32 A = 0; A < 16; ++A)
		{
			const FVector Dir = FRotator(0.f, 22.5f * (float)A, 0.f).Vector();
			for (const float Hgt : { 20.f, 50.f, 90.f, 130.f })
			{
				FHitResult H;
				if (!Trace(F + FVector(0, 0, Hgt), F + FVector(0, 0, Hgt) + Dir * 160.f, H) || H.Distance < 30.f || FMath::Abs(H.ImpactNormal.Z) > 0.3f)
				{
					continue;
				}
				const FVector N = H.ImpactNormal.GetSafeNormal2D();
				if (CatProbe::IsGlass(H.GetComponent()))
				{
					const FString Key = FString::Printf(TEXT("%s|%d|%d|%d|%d"), *GetNameSafe(H.GetComponent()), (int32)FMath::RoundToInt(H.ImpactPoint.X / 80.f),
						(int32)FMath::RoundToInt(H.ImpactPoint.Y / 80.f), (int32)FMath::RoundToInt(F.Z / 150.f), Hgt <= 20.f ? 0 : 1);
					if (!Seen.Contains(Key))
					{
						Seen.Add(Key);
						GlassHits.Add({ F, H.ImpactPoint, N, Hgt, H.GetComponent()->Bounds.GetBox() });
					}
				}
				else if (Hgt == 50.f && !Cast<AInteractableDoor>(H.GetActor()))
				{
					// a wall: it reaches the floor and stands taller than the cat, at the same distance
					FHitResult Lo, Hi;
					const bool bLo = Trace(F + FVector(0, 0, 20.f), F + FVector(0, 0, 20.f) + Dir * (H.Distance + 15.f), Lo) && FMath::Abs(Lo.Distance - H.Distance) < 10.f;
					const bool bHi = Trace(F + FVector(0, 0, 100.f), F + FVector(0, 0, 100.f) + Dir * (H.Distance + 15.f), Hi) && FMath::Abs(Hi.Distance - H.Distance) < 10.f;
					const FString Key = FString::Printf(TEXT("w|%d|%d|%d"), (int32)FMath::RoundToInt(H.ImpactPoint.X / 150.f), (int32)FMath::RoundToInt(H.ImpactPoint.Y / 150.f), (int32)FMath::RoundToInt(F.Z / 150.f));
					if (bLo && bHi && !Seen.Contains(Key))
					{
						Seen.Add(Key);
						WallHits.Add({ F, H.ImpactPoint, N });
					}
				}
			}
		}
	}
	// an open patch of floor for the cat-to-cat cases
	for (const FVector& F : IndoorFloors)
	{
		bool bOpen = true;
		for (int32 A = 0; A < 8 && bOpen; ++A)
		{
			const FVector Dir = FRotator(0.f, 45.f * (float)A, 0.f).Vector();
			FHitResult H;
			bOpen = !Trace(F + FVector(0, 0, 15.f), F + FVector(0, 0, 15.f) + Dir * 130.f, H) && !Trace(F + FVector(0, 0, 40.f), F + FVector(0, 0, 40.f) + Dir * 130.f, H);
		}
		if (bOpen)
		{
			OpenSpot = F;
			bHasOpenSpot = true;
			break;
		}
	}
	for (TActorIterator<ASwattableProp> It(W); It; ++It)
	{
		if (It->GlassPart && It->GlassPart->GetStaticMesh())
		{
			GlassProps.Add({ *It, It->GetActorLocation() });
		}
	}
	UE_LOG(LogCatSim, Log, TEXT("Collision probe: %d indoor floor points, %d glass contacts, %d walls, %d ceilings, %d props with glass, open spot %s, park %s"),
		IndoorFloors.Num(), GlassHits.Num(), WallHits.Num(), Ceilings.Num(), GlassProps.Num(), bHasOpenSpot ? *OpenSpot.ToCompactString() : TEXT("none"), *ParkSpot.ToCompactString());
}

void UCatCollisionProbe::BuildCases()
{
	UWorld* W = GetWorld();
	auto Pick = [](int32 Num, int32 Max)
	{
		// evenly spread indices, deterministic
		TArray<int32> Out;
		for (int32 I = 0; I < FMath::Min(Num, Max); ++I)
		{
			Out.Add(Num <= Max ? I : (I * Num) / Max);
		}
		return Out;
	};
	const float G = 1600.f;
	auto Name = [](const TCHAR* What, const FVector& P) { return FString::Printf(TEXT("%s @ (%.0f %.0f %.0f)"), What, P.X, P.Y, P.Z); };

	// props whose glass part became solid: they must still rest where they were put
	if (GlassProps.Num() > 0)
	{
		FCase C;
		C.Kind = TEXT("prop_glass");
		C.Name = FString::Printf(TEXT("%d props woken"), GlassProps.Num());
		C.Duration = 2.5f;
		C.Setup = [this]()
		{
			for (auto& P : GlassProps)
			{
				if (P.Key.IsValid())
				{
					P.Key->ResetToRest();
					P.Key->Mesh->WakeRigidBody();
				}
			}
			return true;
		};
		Cases.Add(C);
	}

	TArray<int32> Walk, Jump;
	for (int32 I = 0; I < GlassHits.Num(); ++I)
	{
		(GlassHits[I].Height <= 20.f ? Walk : Jump).Add(I);
	}
	for (int32 K : Pick(Walk.Num(), CatProbe::MaxGlassWalk))
	{
		const FGlassHit Hit = GlassHits[Walk[K]];
		FCase C;
		C.Kind = TEXT("glass_walk");
		C.Name = Name(TEXT("glass"), Hit.Point);
		C.Duration = 1.9f;
		C.bPlane = true;
		C.PlanePoint = Hit.Point;
		C.PlaneNormal = Hit.Normal;
		C.PaneBox = Hit.Pane;
		C.Setup = [this, W, Hit]()
		{
			FVector Feet;
			if (!CatProbe::FloorAt(W, PlayerCat(), FVector(Hit.Point.X, Hit.Point.Y, Hit.Floor.Z) + Hit.Normal * 70.f, Feet))
			{
				return false;
			}
			PlaceCat(PlayerCat(), Feet, (-Hit.Normal).Rotation().Yaw);
			PlayerCat()->SetSprinting(true);
			return true;
		};
		C.Drive = [this, Hit](float T) { if (T > CatProbe::Settle) { PlayerCat()->AddMovementInput(-Hit.Normal, 1.f); } };
		Cases.Add(C);
	}
	for (int32 K : Pick(Jump.Num(), CatProbe::MaxGlassJump))
	{
		const FGlassHit Hit = GlassHits[Jump[K]];
		FCase C;
		C.Kind = TEXT("glass_jump");
		C.Name = Name(TEXT("window"), Hit.Point);
		C.Duration = 2.4f;
		C.bPlane = true;
		C.PlanePoint = Hit.Point;
		C.PlaneNormal = Hit.Normal;
		C.PaneBox = Hit.Pane;
		TSharedPtr<bool> bLaunched = MakeShared<bool>(false);
		C.Setup = [this, W, Hit, bLaunched]()
		{
			*bLaunched = false;
			FVector Feet;
			if (!CatProbe::FloorAt(W, PlayerCat(), FVector(Hit.Point.X, Hit.Point.Y, Hit.Floor.Z) + Hit.Normal * 80.f, Feet))
			{
				return false;
			}
			PlaceCat(PlayerCat(), Feet, (-Hit.Normal).Rotation().Yaw);
			return true;
		};
		C.Drive = [this, Hit, bLaunched, G](float T)
		{
			ACatCharacter* P = PlayerCat();
			if (T > CatProbe::Settle && !*bLaunched)
			{
				*bLaunched = true;
				// rise to the pane's height and reach it about at the top of the arc
				const float Feet = P->GetActorLocation().Z - P->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
				const float Vz = FMath::Sqrt(2.f * G * FMath::Max(15.f, (float)(Hit.Point.Z - Feet) - 13.f + 12.f));
				const float Vh = FMath::Clamp(80.f / (Vz / G), 150.f, 650.f);
				P->LaunchCharacter(-Hit.Normal * Vh + FVector(0, 0, Vz), true, true);
			}
			if (*bLaunched)
			{
				P->AddMovementInput(-Hit.Normal, 1.f);
			}
		};
		Cases.Add(C);
	}
	for (int32 K : Pick(WallHits.Num(), CatProbe::MaxWalls))
	{
		const FWallHit Hit = WallHits[K];
		FCase C;
		C.Kind = TEXT("wall_walk");
		C.Name = Name(TEXT("wall"), Hit.Point);
		C.Duration = 1.7f;
		C.bPlane = true;
		C.PlanePoint = Hit.Point;
		C.PlaneNormal = Hit.Normal;
		C.Setup = [this, W, Hit]()
		{
			FVector Feet;
			if (!CatProbe::FloorAt(W, PlayerCat(), FVector(Hit.Point.X, Hit.Point.Y, Hit.Floor.Z) + Hit.Normal * 70.f, Feet))
			{
				return false;
			}
			PlaceCat(PlayerCat(), Feet, (-Hit.Normal).Rotation().Yaw);
			PlayerCat()->SetSprinting(true);
			return true;
		};
		C.Drive = [this, Hit](float T) { if (T > CatProbe::Settle) { PlayerCat()->AddMovementInput(-Hit.Normal, 1.f); } };
		Cases.Add(C);

		FCase Turn = C;
		Turn.Kind = TEXT("wall_turn");
		Turn.Duration = 1.3f;
		Turn.Setup = [this, W, Hit]()
		{
			FVector Feet;
			if (!CatProbe::FloorAt(W, PlayerCat(), FVector(Hit.Point.X, Hit.Point.Y, Hit.Floor.Z) + Hit.Normal * (ACatCharacter::StandRadius + 2.f), Feet))
			{
				return false;
			}
			// alongside the wall, then steer into it: the head swings round towards the wall
			PlaceCat(PlayerCat(), Feet, FVector::CrossProduct(Hit.Normal, FVector::UpVector).Rotation().Yaw);
			return true;
		};
		Cases.Add(Turn);
	}
	{
		// lowest overheads first (under tables, desks, stairs), then rooms spread over the house
		TArray<TPair<FVector, float>> Sorted = Ceilings.FilterByPredicate([](const TPair<FVector, float>& C) { return C.Value > 45.f; });
		Sorted.Sort([](const TPair<FVector, float>& A, const TPair<FVector, float>& B) { return A.Value < B.Value; });
		TArray<int32> Use;
		const int32 Low = FMath::Min(CatProbe::MaxCeilings / 2, Sorted.Num());
		for (int32 I = 0; I < Low; ++I)
		{
			Use.Add(I);
		}
		for (int32 K : Pick(Sorted.Num() - Low, CatProbe::MaxCeilings - Low))
		{
			Use.Add(Low + K);
		}
		for (int32 I : Use)
		{
			if (!Sorted.IsValidIndex(I))
			{
				continue;
			}
			const FVector Feet = Sorted[I].Key;
			const float H = Sorted[I].Value;
			FCase C;
			C.Kind = TEXT("ceiling_jump");
			C.Name = FString::Printf(TEXT("%s, %.0f cm overhead"), *Name(TEXT("floor"), Feet), H);
			C.Duration = 1.8f;
			C.bPlane = true;
			C.PlanePoint = Feet + FVector(0, 0, H);
			C.PlaneNormal = FVector(0, 0, -1.f);
			TSharedPtr<bool> bLaunched = MakeShared<bool>(false);
			C.Setup = [this, Feet, bLaunched]()
			{
				*bLaunched = false;
				PlaceCat(PlayerCat(), Feet, 0.f);
				return true;
			};
			C.Drive = [this, H, bLaunched, G](float T)
			{
				if (T > CatProbe::Settle && !*bLaunched)
				{
					*bLaunched = true;
					PlayerCat()->LaunchCharacter(FVector(0, 0, FMath::Min(910.f, FMath::Sqrt(2.f * G * FMath::Max(20.f, H - 26.f + 15.f)))), true, true);
				}
			};
			Cases.Add(C);
		}
	}
	{
		for (int32 K : Pick(Walk.Num(), CatProbe::MaxUncrouch))
		{
			const FGlassHit Hit = GlassHits[Walk[K]];
			FCase C;
			C.Kind = TEXT("glass_standup");
			C.Name = Name(TEXT("glass"), Hit.Point);
			C.Duration = 1.8f;
			C.bPlane = true;
			C.PlanePoint = Hit.Point;
			C.PlaneNormal = Hit.Normal;
			C.PaneBox = Hit.Pane;
			TSharedPtr<int32> Step = MakeShared<int32>(0);
			C.Setup = [this, W, Hit, Step]()
			{
				*Step = 0;
				FVector Feet;
				if (!CatProbe::FloorAt(W, PlayerCat(), FVector(Hit.Point.X, Hit.Point.Y, Hit.Floor.Z) + Hit.Normal * 70.f, Feet))
				{
					return false;
				}
				PlaceCat(PlayerCat(), Feet, 0.f);
				PlayerCat()->SetCrouchHeld(true);
				return true;
			};
			C.Drive = [this, Hit, Step](float T)
			{
				ACatCharacter* P = PlayerCat();
				if (*Step == 0 && T >= 0.35f)
				{
					// crouched (5.5 cm radius) right against the pane, alongside it, then stand up
					*Step = 1;
					const FVector L = P->GetActorLocation();
					const FVector At = FVector(Hit.Point.X, Hit.Point.Y, L.Z) + Hit.Normal * (ACatCharacter::CrouchRadius + 0.8f);
					P->SetActorLocationAndRotation(At, FVector::CrossProduct(Hit.Normal, FVector::UpVector).Rotation(), false, nullptr, ETeleportType::TeleportPhysics);
				}
				else if (*Step == 1 && T >= 0.8f)
				{
					*Step = 2;
					P->SetCrouchHeld(false);
				}
			};
			Cases.Add(C);
		}
	}
	// every door, or every Nth by id (-CatProbeDoorStride=N): the neighbourhood rigs add ~500 doors
	TArray<AInteractableDoor*> Doors;
	for (TActorIterator<AInteractableDoor> It(W); It; ++It)
	{
		Doors.Add(*It);
	}
	Doors.Sort([](const AInteractableDoor& A, const AInteractableDoor& B) { return A.DoorId.LexicalLess(B.DoorId); });
	int32 Stride = 1;
	FParse::Value(FCommandLine::Get(), TEXT("CatProbeDoorStride="), Stride);
	Stride = FMath::Max(1, Stride);
	for (int32 I = Doors.Num() - 1; I >= 0; --I)
	{
		if (I % Stride != 0)
		{
			Doors.RemoveAt(I);
		}
	}
	for (AInteractableDoor* D : Doors)
	{
		const bool bOverhead = D->DoorType == ECatDoorType::Overhead;
		FCase C;
		C.Kind = TEXT("door_close");
		C.Name = D->DoorId.ToString();
		C.Door = D;
		C.bDeferMeasure = true;
		C.Duration = bOverhead ? 9.f : 4.5f;
		struct FState { FVector Spot; float Yaw = 0.f; bool bPlaced = false; bool bClosed = false; };
		TSharedPtr<FState> S = MakeShared<FState>();
		TWeakObjectPtr<AInteractableDoor> WD(D);
		C.Setup = [this, W, WD, S]()
		{
			*S = FState();
			if (!WD.IsValid())
			{
				return false;
			}
			WD->ResetToInitial();
			if (FMath::Abs(WD->GetCurrentOpen()) > 0.5f)
			{
				return false; // starts open: no closed pose to stand in
			}
			FBox B = WD->Leaf->Bounds.GetBox();
			if (WD->LeafGlass->GetStaticMesh())
			{
				B += WD->LeafGlass->Bounds.GetBox();
			}
			const FVector Mid = B.GetCenter();
			if (!CatProbe::FloorAt(W, PlayerCat(), FVector(Mid.X, Mid.Y, B.Min.Z + 10.f), S->Spot, false))
			{
				return false;
			}
			// face through the doorway: across the leaf's thin side
			const FVector E = B.GetExtent();
			S->Yaw = E.X < E.Y ? 0.f : 90.f;
			Cur.BlockedByCat = -WD->NumBlockedByCat;
			PlaceCat(PlayerCat(), ParkSpot, 0.f);
			WD->Open(S->Spot + FVector(0, 0, 1.f));
			return true;
		};
		C.Drive = [this, WD, S, bOverhead](float T)
		{
			const float OpenTime = bOverhead ? 4.f : 1.3f;
			if (!WD.IsValid())
			{
				return;
			}
			if (!S->bPlaced && T >= OpenTime)
			{
				S->bPlaced = true;
				PlaceCat(PlayerCat(), S->Spot, S->Yaw);
				PlacedAt = PlayerCat()->GetActorLocation();
				bMeasuring = true;
			}
			else if (S->bPlaced && !S->bClosed && T >= OpenTime + 0.4f)
			{
				S->bClosed = true;
				PlacedAt = PlayerCat()->GetActorLocation(); // after it settled onto the floor
				WD->Close();
			}
		};
		Cases.Add(C);
	}
	for (AInteractableDoor* D : Doors)
	{
		// walk through the fully open doorway, from the side the leaf swings away from (fixes on only)
		const bool bOverhead = D->DoorType == ECatDoorType::Overhead;
		const float OpenTime = bOverhead ? 4.f : (D->DoorType == ECatDoorType::Sliding ? 1.1f : 1.3f);
		FCase C;
		C.Kind = TEXT("door_pass");
		C.Name = D->DoorId.ToString();
		C.Door = D;
		C.bDeferMeasure = true;
		C.bPlane = true;
		C.Duration = OpenTime + 3.5f;
		struct FState { FVector Spot; FVector Dir; bool bPlaced = false; };
		TSharedPtr<FState> S = MakeShared<FState>();
		TWeakObjectPtr<AInteractableDoor> WD(D);
		C.Setup = [this, W, WD, S]()
		{
			*S = FState();
			if (Mode == 0 || !WD.IsValid())
			{
				return false;
			}
			WD->ResetToInitial();
			if (FMath::Abs(WD->GetCurrentOpen()) > 0.5f)
			{
				return false;
			}
			FBox B = WD->Leaf->Bounds.GetBox();
			if (WD->LeafGlass->GetStaticMesh())
			{
				B += WD->LeafGlass->Bounds.GetBox();
			}
			// the leaf is modelled along its local X, thin along local Y (exporter door frame)
			const FVector Across = FRotator(0.f, WD->ClosedYaw, 0.f).RotateVector(FVector(0.f, 1.f, 0.f));
			float Side = -1.f;
			if (WD->DoorType == ECatDoorType::Hinged && WD->PreferredOpenSign != 0)
			{
				// a +yaw swing carries the leaf towards local +Y: start on the other side
				Side = WD->PreferredOpenSign > 0 ? -1.f : 1.f;
			}
			else if (WD->DoorType == ECatDoorType::Overhead)
			{
				Side = FVector::DotProduct(WD->OverheadInward, Across) > 0.f ? -1.f : 1.f;
			}
			const FVector Mid = B.GetCenter();
			const FVector From = FVector(Mid.X, Mid.Y, B.Min.Z + 10.f) + Across * Side * 70.f;
			if (!CatProbe::FloorAt(W, PlayerCat(), From, S->Spot, false))
			{
				return false;
			}
			S->Dir = -Across * Side;
			FCase& Me = Cases[Index]; // Setup runs while Index is this case
			Me.PlanePoint = Mid;
			Me.PlaneNormal = -S->Dir;
			Me.PaneBox = B;
			WD->Open(S->Spot);
			return true;
		};
		C.Drive = [this, WD, S, OpenTime](float T)
		{
			if (!WD.IsValid())
			{
				return;
			}
			if (!S->bPlaced && T >= OpenTime)
			{
				S->bPlaced = true;
				PlaceCat(PlayerCat(), S->Spot, S->Dir.Rotation().Yaw);
				PlacedAt = PlayerCat()->GetActorLocation();
				bMeasuring = true;
			}
			else if (S->bPlaced)
			{
				PlayerCat()->AddMovementInput(S->Dir, 1.f);
			}
		};
		Cases.Add(C);
	}
	if (bHasOpenSpot)
	{
		struct FApproach { const TCHAR* Name; FVector From; bool bBoth; };
		const FApproach Approaches[] = {
			{ TEXT("head-on"), FVector(100.f, 0, 0), false },
			{ TEXT("from the side"), FVector(0, 90.f, 0), false },
			{ TEXT("from behind"), FVector(-100.f, 0, 0), false },
			{ TEXT("both walking"), FVector(110.f, 0, 0), true },
		};
		for (const FApproach& A : Approaches)
		{
			FCase C;
			C.Kind = TEXT("cat_bump");
			C.Name = A.Name;
			C.Duration = 2.f;
			C.bOtherCat = true;
			const FVector Spot = OpenSpot;
			const FVector From = A.From;
			const bool bBoth = A.bBoth;
			C.Setup = [this, Spot, From]()
			{
				if (!OtherCat())
				{
					return false;
				}
				PlaceCat(OtherCat(), Spot, 0.f);
				PlaceCat(PlayerCat(), Spot + From, (-From).Rotation().Yaw);
				return true;
			};
			C.Drive = [this, From, bBoth](float T)
			{
				if (T > CatProbe::Settle)
				{
					PlayerCat()->AddMovementInput(-From.GetSafeNormal(), 1.f);
					if (bBoth && OtherCat())
					{
						OtherCat()->AddMovementInput(From.GetSafeNormal(), 1.f);
					}
				}
			};
			Cases.Add(C);
		}
	}
	FString Kinds;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatProbeKinds="), Kinds, false) && !Kinds.IsEmpty())
	{
		TArray<FString> Keep;
		Kinds.ParseIntoArray(Keep, TEXT(","), true);
		Cases.RemoveAll([&Keep](const FCase& C) { return !Keep.Contains(C.Kind); });
	}
	FString Names;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatProbeNames="), Names, false) && !Names.IsEmpty())
	{
		TArray<FString> Keep;
		Names.ParseIntoArray(Keep, TEXT(","), true);
		Cases.RemoveAll([&Keep](const FCase& C) { return C.Kind.StartsWith(TEXT("door_")) && !Keep.Contains(C.Name); }); // door cases only
	}
	UE_LOG(LogCatSim, Log, TEXT("Collision probe: %d cases per mode"), Cases.Num());
}

void UCatCollisionProbe::BeginMode(int32 NewMode)
{
	Mode = NewMode;
	Index = 0;
	if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("cat.CollisionFixes")))
	{
		V->Set(Mode, ECVF_SetByCode);
	}
	UWorld* W = GetWorld();
	if (UCatDemoSubsystem* D = UCatDemoSubsystem::Get(this))
	{
		D->ResetHouse();
	}
	for (TActorIterator<AInteractableDoor> It(W); It; ++It)
	{
		It->ApplyCollisionFixes();
	}
	for (TActorIterator<ASwattableProp> It(W); It; ++It)
	{
		It->ApplyCollisionFixes();
	}
	UE_LOG(LogCatSim, Log, TEXT("Collision probe: ===== cat.CollisionFixes %d ====="), Mode);
}

void UCatCollisionProbe::StartCase()
{
	if (!Cases.IsValidIndex(Index))
	{
		if (Mode == 0)
		{
			BeginMode(1);
			return;
		}
		WriteReport();
		Stage = 3;
		if (FParse::Param(FCommandLine::Get(), TEXT("CatProbeQuit")))
		{
			FPlatformMisc::RequestExit(false, TEXT("CatCollisionProbe"));
		}
		return;
	}
	const FCase& C = Cases[Index];
	Cur = FResult();
	Cur.Kind = C.Kind;
	Cur.Name = C.Name;
	Cur.Mode = Mode;
	ACatCharacter* P = PlayerCat();
	if (!P)
	{
		return;
	}
	P->SetCrouchHeld(false);
	P->SetSprinting(false);
	P->ReturnToLocomotion(0.f);
	Park();
	if (!C.Setup || !C.Setup())
	{
		Cur.bSkipped = true;
		Results.Add(Cur);
		++Index;
		return;
	}
	PlacedAt = P->GetActorLocation();
	CaseTime = 0.f;
	bLive = true;
	bMeasuring = !C.bDeferMeasure;
	Pushes0 = P->BodyClearance->NumPushes;
	Holds0 = P->BodyClearance->NumLedgeHolds;
	Turns0 = P->BodyClearance->NumTurns;
}

void UCatCollisionProbe::MeasureFrame()
{
	UWorld* W = GetWorld();
	const FCase& C = Cases[Index];
	ACatCharacter* P = PlayerCat();
	if (!P)
	{
		return;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatProbePen), false);
	FCollisionResponseParams R;
	CatProbe::WorldParams(W, P, Q, R);
	const ECollisionChannel Ch = P->GetCapsuleComponent()->GetCollisionObjectType();
	const FVector Centre = P->GetCapsuleComponent()->GetComponentLocation();
	TArray<TPair<FString, FVector>> Pts;
	CatProbe::BodyPoints(P, Pts);
	float FramePen = 0.f, FramePlane = 0.f;
	for (const TPair<FString, FVector>& Pt : Pts)
	{
		FHitResult H;
		if (W->LineTraceSingleByChannel(H, Centre, Pt.Value, Ch, Q, R) && !H.bStartPenetrating)
		{
			const float Pen = (float)FVector::Dist(Centre, Pt.Value) - H.Distance;
			FramePen = FMath::Max(FramePen, Pen);
			if (Pen > Cur.MaxPen)
			{
				Cur.MaxPen = Pen;
				Cur.MaxPenPoint = Pt.Key;
				const float FeetZ = (float)Centre.Z - P->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
				Cur.MaxPenWhat = FString::Printf(TEXT("%s / %s, %.0f cm up, at (%.0f %.0f %.0f)"),
					H.GetActor() ? *H.GetActor()->GetName() : TEXT("-"), H.GetComponent() ? *H.GetComponent()->GetName() : TEXT("-"),
					(float)H.ImpactPoint.Z - FeetZ, H.ImpactPoint.X, H.ImpactPoint.Y, H.ImpactPoint.Z);
			}
		}
		if (C.bPlane)
		{
			FramePlane = FMath::Max(FramePlane, (float)-FVector::DotProduct(Pt.Value - C.PlanePoint, C.PlaneNormal));
		}
	}
	Cur.MaxPlanePen = FMath::Max(Cur.MaxPlanePen, FramePlane);
	Cur.EndPen = FramePen;
	Cur.EndPlanePen = FramePlane;
	if (C.bPlane)
	{
		// past the plane, and within the pane (an angled bay pane's plane runs through the room beside it)
		const float Past = (float)-FVector::DotProduct(Centre - C.PlanePoint, C.PlaneNormal);
		const FVector OnPlane = Centre + C.PlaneNormal * Past;
		if (!C.PaneBox.IsValid || C.PaneBox.ExpandBy(25.f).IsInside(OnPlane))
		{
			Cur.MaxCross = FMath::Max(Cur.MaxCross, Past);
		}
	}
	if (C.bOtherCat && OtherCat())
	{
		Cur.MaxCatDepth = FMath::Max(Cur.MaxCatDepth, CatProbe::BodyDepth(P, OtherCat()));
	}
}

void UCatCollisionProbe::EndCase()
{
	const FCase& C = Cases[Index];
	ACatCharacter* P = PlayerCat();
	if (C.Door.IsValid() && P)
	{
		Cur.DoorOpenAtEnd = FMath::Abs(C.Door->GetCurrentOpen());
		Cur.BlockedByCat += C.Door->NumBlockedByCat;
		Cur.Shove = (float)FVector::Dist2D(P->GetActorLocation(), PlacedAt);
		C.Door->ResetToInitial();
	}
	if (C.Kind == TEXT("prop_glass"))
	{
		int32 Moved = 0;
		for (const auto& Prop : GlassProps)
		{
			if (Prop.Key.IsValid())
			{
				const float D = (float)FVector::Dist(Prop.Key->GetActorLocation(), Prop.Value);
				Cur.Shove = FMath::Max(Cur.Shove, D);
				Moved += D > 2.f ? 1 : 0;
				if (D > 2.f)
				{
					UE_LOG(LogCatSim, Log, TEXT("Collision probe:   prop %s moved %.1f cm after waking"), *Prop.Key->PropId.ToString(), D);
				}
				Prop.Key->ResetToRest();
			}
		}
		Cur.BlockedByCat = Moved;
	}
	if (P)
	{
		Cur.Pushes = P->BodyClearance->NumPushes - Pushes0;
		Cur.LedgeHolds = P->BodyClearance->NumLedgeHolds - Holds0;
		Cur.Turns = P->BodyClearance->NumTurns - Turns0;
		auto State = [](const ACatCharacter* X)
		{
			return FString::Printf(TEXT("%s mode %d posture %d%s%s%s"), *X->GetName(), (int32)X->GetCharacterMovement()->MovementMode, (int32)X->GetPosture(),
				X->BodyClearance->IsResolving() ? TEXT(" resolving") : TEXT(""), X->CombatComp && X->CombatComp->IsInFight() ? TEXT(" FIGHT") : TEXT(""),
				X->SocialComp && X->SocialComp->IsBusy() ? TEXT(" SOCIAL") : TEXT(""));
		};
		Cur.EndState = State(P);
		if (C.PaneBox.IsValid)
		{
			// where the cat ended relative to the pane: over its top edge is a jump over a low panel, not a clip
			const FVector L = P->GetActorLocation();
			const float Feet = (float)L.Z - P->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
			Cur.EndState += FString::Printf(TEXT(" | pane z %.0f..%.0f, cat feet %.0f at (%.0f %.0f)"), C.PaneBox.Min.Z, C.PaneBox.Max.Z, Feet, L.X, L.Y);
		}
		if (C.bOtherCat && OtherCat())
		{
			Cur.EndState += TEXT(" | ") + State(OtherCat());
		}
	}
	if (Cur.MaxPen > 5.f)
	{
		Cur.EndState += TEXT(" | deepest in ") + Cur.MaxPenWhat;
	}
	UE_LOG(LogCatSim, Log, TEXT("Collision probe: [fixes %d] %-13s %-44s pen %5.1f (%-5s) end %5.1f plane %5.1f end %5.1f cross %5.1f cats %5.1f shove %5.1f door %5.1f blocked %d | pushes %d holds %d turns %d | %s"),
		Mode, *Cur.Kind, *Cur.Name, Cur.MaxPen, *Cur.MaxPenPoint, Cur.EndPen, Cur.MaxPlanePen, Cur.EndPlanePen, Cur.MaxCross, Cur.MaxCatDepth, Cur.Shove, Cur.DoorOpenAtEnd, Cur.BlockedByCat,
		Cur.Pushes, Cur.LedgeHolds, Cur.Turns, *Cur.EndState);
	Results.Add(Cur);
	if (P)
	{
		P->SetCrouchHeld(false);
		P->SetSprinting(false);
	}
	++Index;
	bLive = false;
}

void UCatCollisionProbe::WriteReport()
{
	auto Esc = [](const FString& S) { return S.Replace(TEXT("\\"), TEXT("\\\\")).Replace(TEXT("\""), TEXT("\\\"")); };
	FString J = TEXT("{\n  \"cases\": [\n");
	for (int32 I = 0; I < Results.Num(); ++I)
	{
		const FResult& R = Results[I];
		J += FString::Printf(TEXT("    {\"kind\": \"%s\", \"name\": \"%s\", \"fixes\": %d, \"skipped\": %s, \"pen_cm\": %.1f, \"pen_point\": \"%s\", \"pen_in\": \"%s\", \"plane_pen_cm\": %.1f, \"cross_cm\": %.1f, \"cat_depth_cm\": %.1f, \"shove_cm\": %.1f, \"door_open_at_end\": %.2f, \"blocked\": %d, \"end_pen_cm\": %.1f, \"end_plane_pen_cm\": %.1f, \"pushes\": %d, \"ledge_holds\": %d, \"turns\": %d, \"end_state\": \"%s\"}%s\n"),
			*R.Kind, *Esc(R.Name), R.Mode, R.bSkipped ? TEXT("true") : TEXT("false"), R.MaxPen, *R.MaxPenPoint, *Esc(R.MaxPenWhat), R.MaxPlanePen, R.MaxCross, R.MaxCatDepth, R.Shove, R.DoorOpenAtEnd, R.BlockedByCat,
			R.EndPen, R.EndPlanePen, R.Pushes, R.LedgeHolds, R.Turns, *Esc(R.EndState),
			I + 1 < Results.Num() ? TEXT(",") : TEXT(""));
	}
	J += TEXT("  ],\n  \"summary\": {\n");
	TArray<FString> Kinds;
	for (const FResult& R : Results)
	{
		Kinds.AddUnique(R.Kind);
	}
	for (int32 K = 0; K < Kinds.Num(); ++K)
	{
		J += FString::Printf(TEXT("    \"%s\": {"), *Kinds[K]);
		for (int32 M = 0; M < 2; ++M)
		{
			int32 N = 0, Crossed = 0, Passed = 0, Over5 = 0, EndOver5 = 0;
			float PenSum = 0.f, PenMax = 0.f, PlaneMax = 0.f, PlaneSum = 0.f, CatMax = 0.f, ShoveMax = 0.f, EndSum = 0.f;
			for (const FResult& R : Results)
			{
				if (R.Kind != Kinds[K] || R.Mode != M || R.bSkipped)
				{
					continue;
				}
				++N;
				PenSum += R.MaxPen;
				PenMax = FMath::Max(PenMax, R.MaxPen);
				PlaneSum += R.MaxPlanePen;
				PlaneMax = FMath::Max(PlaneMax, R.MaxPlanePen);
				CatMax = FMath::Max(CatMax, R.MaxCatDepth);
				ShoveMax = FMath::Max(ShoveMax, R.Shove);
				Crossed += R.MaxCross > 2.f ? 1 : 0;
				Passed += R.MaxCross > 40.f ? 1 : 0;
				Over5 += FMath::Max(R.MaxPen, R.MaxPlanePen) > 5.f ? 1 : 0;
				const float End = FMath::Max(R.EndPen, R.EndPlanePen);
				EndSum += End;
				EndOver5 += End > 5.f ? 1 : 0;
			}
			J += FString::Printf(TEXT("\"%s\": {\"n\": %d, \"pen_mean\": %.1f, \"pen_max\": %.1f, \"plane_pen_mean\": %.1f, \"plane_pen_max\": %.1f, \"cases_over_5cm\": %d, \"end_pen_mean\": %.1f, \"end_cases_over_5cm\": %d, \"crossed\": %d, \"passed_40cm\": %d, \"cat_depth_max\": %.1f, \"shove_max\": %.1f}%s"),
				M == 0 ? TEXT("fixes_off") : TEXT("fixes_on"), N, N ? PenSum / N : 0.f, PenMax, N ? PlaneSum / N : 0.f, PlaneMax, Over5, N ? EndSum / N : 0.f, EndOver5, Crossed, Passed, CatMax, ShoveMax, M == 0 ? TEXT(", ") : TEXT(""));
			UE_LOG(LogCatSim, Log, TEXT("Collision probe: SUMMARY %-13s fixes %d  n %2d  pen mean %5.1f max %5.1f  plane mean %5.1f max %5.1f  >5cm %2d  at end: mean %5.1f >5cm %2d  crossed %2d  passed %3d  cats %5.1f  shove %5.1f"),
				*Kinds[K], M, N, N ? PenSum / N : 0.f, PenMax, N ? PlaneSum / N : 0.f, PlaneMax, Over5, N ? EndSum / N : 0.f, EndOver5, Crossed, Passed, CatMax, ShoveMax);
		}
		J += K + 1 < Kinds.Num() ? TEXT("},\n") : TEXT("}\n");
	}
	J += TEXT("  }\n}\n");
	const FString Path = FPaths::ProjectSavedDir() / TEXT("CollisionProbe/report.json");
	FFileHelper::SaveStringToFile(J, *Path);
	UE_LOG(LogCatSim, Log, TEXT("Collision probe: done, report %s"), *FPaths::ConvertRelativePathToFull(Path));
}

void UCatCollisionProbe::Tick(float Dt)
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
		if (Time > 3.f && PlayerCat())
		{
			FindSpots();
			BuildCases();
			BeginMode(0);
			Stage = 2;
		}
		break;
	case 2:
		if (!bLive)
		{
			StartCase();
			break;
		}
		CaseTime += Dt;
		if (Cases[Index].Drive)
		{
			Cases[Index].Drive(CaseTime);
		}
		if (CaseTime >= CatProbe::Settle && bMeasuring)
		{
			MeasureFrame();
		}
		if (CaseTime >= Cases[Index].Duration)
		{
			EndCase();
		}
		break;
	default:
		break;
	}
}
