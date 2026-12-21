#include "CatNavJumpLinkBuilder.h"
#include "CatAIController.h"
#include "CatJumpComponent.h"
#include "CatWorldData.h"
#include "NavLinkCustomComponent.h"
#include "NavigationSystem.h"
#include "Navigation/PathFollowingComponent.h"
#include "Engine/World.h"
#include "TimerManager.h"

ACatNavJumpLinkBuilder::ACatNavJumpLinkBuilder()
{
	PrimaryActorTick.bCanEverTick = false;
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;
}

void ACatNavJumpLinkBuilder::BeginPlay()
{
	Super::BeginPlay();
	BuildLinks();
}

bool ACatNavJumpLinkBuilder::FindFloorNear(const FVector& Top, const FVector2D& Extent, const FVector& Dir, FVector& OutFloor, FVector& OutEdge) const
{
	UWorld* W = GetWorld();
	const float Hx = FMath::Max(10.f, Extent.X * 0.5f - 10.f);
	const float Hy = FMath::Max(10.f, Extent.Y * 0.5f - 10.f);
	const float Tx = FMath::Abs(Dir.X) > 1e-3f ? Hx / FMath::Abs(Dir.X) : 1e6f;
	const float Ty = FMath::Abs(Dir.Y) > 1e-3f ? Hy / FMath::Abs(Dir.Y) : 1e6f;
	const float EdgeDist = FMath::Min(Tx, Ty);
	OutEdge = Top + Dir * EdgeDist;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatLinkFloor), true, this);
	for (float Out = 45.f; Out <= MaxHorizontal; Out += 30.f)
	{
		const FVector P = OutEdge + Dir * Out;
		FHitResult Hit;
		if (!W->LineTraceSingleByChannel(Hit, FVector(P.X, P.Y, Top.Z - 8.f), FVector(P.X, P.Y, Top.Z - MaxGain - 40.f), ECC_Visibility, Q))
		{
			continue;
		}
		if (Hit.ImpactNormal.Z < 0.7f || Hit.bStartPenetrating)
		{
			continue;
		}
		const float Gain = Top.Z - Hit.ImpactPoint.Z;
		if (Gain < MinGain || Gain > MaxGain)
		{
			return false;
		}
		// need room for a standing cat there
		const bool bBlocked = W->OverlapBlockingTestByChannel(Hit.ImpactPoint + FVector(0, 0, 16.f), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(9.f, 13.f), Q);
		if (bBlocked)
		{
			continue;
		}
		OutFloor = Hit.ImpactPoint;
		return true;
	}
	return false;
}

int32 ACatNavJumpLinkBuilder::BuildLinks()
{
	for (UNavLinkCustomComponent* L : Links)
	{
		if (L)
		{
			L->DestroyComponent();
		}
	}
	Links.Reset();
	Info.Reset();

	UWorld* W = GetWorld();
	UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(W);
	// The navmesh is generated at runtime (RuntimeGeneration=Dynamic): wait until its tiles exist, otherwise every
	// floor/perch projection fails. Links are built once; registering them dirties their tiles again, so
	// rebuilding on every generation-finished event would loop.
	if (!Nav || !Nav->GetDefaultNavDataInstance(FNavigationSystem::DontCreate) || Nav->IsNavigationBuildInProgress())
	{
		if (++Attempts < 90)
		{
			W->GetTimerManager().SetTimer(RetryTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { BuildLinks(); }), 1.f, false);
		}
		else
		{
			UE_LOG(LogCatSim, Warning, TEXT("CatNavJumpLinkBuilder: navigation never finished building; no jump links"));
		}
		return 0;
	}

	TArray<FCatPerch> Perches;
	if (const UCatWorldData* D = UCatWorldData::Get(this))
	{
		Perches = D->GetPerches();
	}
	if (Perches.Num() == 0)
	{
		TArray<FCatCameraShot> C;
		TArray<FCatLawn> L;
		UCatWorldData::LoadFromFolder(UCatWorldData::DataFolder(), Perches, C, L);
	}

	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatLinkArc), false, this);
	for (const FCatPerch& P : Perches)
	{
		// refine the perch top with a downward trace (manifest top = bbox max, may be a cushion crown)
		FVector Top = P.Top;
		FHitResult TopHit;
		if (W->LineTraceSingleByChannel(TopHit, Top + FVector(0, 0, 40.f), Top - FVector(0, 0, 60.f), ECC_Visibility, Q) && TopHit.ImpactNormal.Z >= 0.68f)
		{
			Top = TopHit.ImpactPoint;
		}
		struct FCand { FVector Low, High; float Yaw; float Score; };
		TArray<FCand> Cands;
		for (int32 K = 0; K < 12; ++K)
		{
			const float Yaw = K * 30.f;
			const FVector Dir = FRotator(0.f, Yaw, 0.f).Vector();
			FVector Floor, Edge;
			if (!FindFloorNear(Top, P.Extent, Dir, Floor, Edge))
			{
				continue;
			}
			FHitResult EdgeHit;
			if (!W->LineTraceSingleByChannel(EdgeHit, Edge + FVector(0, 0, 30.f), Edge - FVector(0, 0, 40.f), ECC_Visibility, Q) || EdgeHit.ImpactNormal.Z < 0.68f)
			{
				continue;
			}
			const FVector High = EdgeHit.ImpactPoint;
			FNavLocation NL, NH;
			if (!Nav->ProjectPointToNavigation(Floor, NL, FVector(30.f, 30.f, 40.f)) || !Nav->ProjectPointToNavigation(High, NH, FVector(30.f, 30.f, 30.f)))
			{
				continue;
			}
			if (FMath::Abs(NH.Location.Z - High.Z) > 20.f || FMath::Abs(NL.Location.Z - Floor.Z) > 25.f)
			{
				continue; // snapped onto a different surface
			}
			// ballistic arc must be clear both ways
			FVector V; float T, Apex;
			bool bClear = false;
			for (float H : { 18.f, 30.f, 42.f })
			{
				if (!UCatJumpComponent::SolveBallistic(NL.Location, NH.Location, UCatJumpComponent::CatGravity_Static(), H, V, T, Apex))
				{
					continue;
				}
				bClear = true;
				FVector Prev = NL.Location + FVector(0, 0, 14.f);
				for (int32 S = 1; S <= 10 && bClear; ++S)
				{
					const float Tt = T * S / 10.f;
					const FVector Pt = NL.Location + FVector(V.X * Tt, V.Y * Tt, V.Z * Tt - 0.5f * UCatJumpComponent::CatGravity_Static() * Tt * Tt) + FVector(0, 0, 16.f);
					if (W->SweepTestByChannel(Prev, Pt, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(7.f), Q))
					{
						bClear = false;
					}
					Prev = Pt;
				}
				if (bClear)
				{
					break;
				}
			}
			if (!bClear)
			{
				continue;
			}
			const float Gain = NH.Location.Z - NL.Location.Z;
			Cands.Add({ NL.Location, NH.Location, Yaw, (float)(-FMath::Abs(Gain - 80.f) * 0.2f - FVector::Dist2D(NL.Location, NH.Location) * 0.1f) });
		}
		Cands.Sort([](const FCand& A, const FCand& B) { return A.Score > B.Score; });
		TArray<float> UsedYaws;
		for (const FCand& C : Cands)
		{
			if (UsedYaws.Num() >= LinksPerPerch)
			{
				break;
			}
			bool bClose = false;
			for (float U : UsedYaws)
			{
				bClose |= FMath::Abs(FMath::FindDeltaAngleDegrees(U, C.Yaw)) < 75.f;
			}
			if (bClose)
			{
				continue;
			}
			UsedYaws.Add(C.Yaw);
			UNavLinkCustomComponent* L = NewObject<UNavLinkCustomComponent>(this, NAME_None, RF_Transient);
			// link points are relative to the owning actor
			L->SetLinkData(GetActorTransform().InverseTransformPosition(C.Low), GetActorTransform().InverseTransformPosition(C.High), ENavLinkDirection::BothWays);
			L->SetMoveReachedLink(this, &ACatNavJumpLinkBuilder::OnLinkReached);
			L->RegisterComponent();
			Links.Add(L);
			Info.Add({ P.Id, C.Low, C.High });
		}
	}
	if (Links.Num() == 0 && Perches.Num() > 0 && ++Attempts < 90)
	{
		// the dynamic build may not have started yet when this first runs; nothing was registered, so retrying is safe
		W->GetTimerManager().SetTimer(RetryTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { BuildLinks(); }), 1.f, false);
		return 0;
	}
	UE_LOG(LogCatSim, Log, TEXT("CatNavJumpLinkBuilder: %d ballistic jump links over %d perches (attempt %d)"), Links.Num(), Perches.Num(), Attempts + 1);
	return Links.Num();
}

void ACatNavJumpLinkBuilder::OnLinkReached(UNavLinkCustomComponent* Link, UObject* PathComp, const FVector& DestPoint)
{
	UPathFollowingComponent* PF = Cast<UPathFollowingComponent>(PathComp);
	ACatAIController* AI = PF ? Cast<ACatAIController>(PF->GetOwner()) : nullptr;
	if (AI && AI->BeginLinkJump(Link, DestPoint))
	{
		return;
	}
	if (PF)
	{
		PF->FinishUsingCustomLink(Link);
	}
}
