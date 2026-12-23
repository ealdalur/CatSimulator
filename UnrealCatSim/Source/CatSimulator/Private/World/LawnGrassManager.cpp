#include "LawnGrassManager.h"
#include "CatWorldData.h"
#include "CatEventSubsystem.h"
#include "CatCharacter.h"
#include "CatGraphicsSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "PhysicalMaterials/PhysicalMaterial.h"

ALawnGrassManager::ALawnGrassManager()
{
	PrimaryActorTick.bCanEverTick = true;
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;
	auto Make = [&](const TCHAR* Name, float CullEnd)
	{
		UHierarchicalInstancedStaticMeshComponent* H = CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(Name);
		H->SetupAttachment(Root);
		H->SetMobility(EComponentMobility::Static);
		H->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		H->SetCanEverAffectNavigation(false);
		H->SetCastShadow(true);
		H->bCastDynamicShadow = true;
		H->InstanceStartCullDistance = (int32)(CullEnd * 0.8f);
		H->InstanceEndCullDistance = (int32)CullEnd;
		H->bEvaluateWorldPositionOffsetInRayTracing = false;
		H->bVisibleInRayTracing = true;
		H->bAffectDistanceFieldLighting = false;
		H->bUseAsOccluder = false;
		H->SetGenerateOverlapEvents(false);
		return H;
	};
	HeroGrass = Make(TEXT("HeroGrass"), 6000.f);
	NeighborGrass = Make(TEXT("NeighborGrass"), 6000.f);
}

int32 ALawnGrassManager::GetNumInstances() const
{
	return HeroGrass->GetInstanceCount() + NeighborGrass->GetInstanceCount();
}

bool ALawnGrassManager::IsLawnHit(const FHitResult& Hit) const
{
	if (Hit.ImpactNormal.Z < 0.75f)
	{
		return false;
	}
	if (const UPhysicalMaterial* PM = Hit.PhysMaterial.Get())
	{
		const FString N = PM->GetName();
		if (N.Contains(TEXT("Grass")) || N.Contains(TEXT("Lawn")))
		{
			return true;
		}
		if (!N.Contains(TEXT("Default")))
		{
			return false; // a known non-grass surface (concrete path, pool deck...)
		}
	}
	if (UPrimitiveComponent* C = Hit.GetComponent())
	{
		int32 Section = 0;
		if (UMaterialInterface* M = C->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Section))
		{
			const FString N = M->GetName();
			return N.Contains(TEXT("Grass")) || N.Contains(TEXT("Lawn")) || N.Contains(TEXT("Turf"));
		}
	}
	return false;
}

void ALawnGrassManager::Regenerate()
{
	HeroGrass->ClearInstances();
	NeighborGrass->ClearInstances();
	if (TuftMesh)
	{
		HeroGrass->SetStaticMesh(TuftMesh);
		NeighborGrass->SetStaticMesh(TuftMesh);
	}
	if (GrassMaterial)
	{
		HeroGrass->SetMaterial(0, GrassMaterial);
		NeighborGrass->SetMaterial(0, GrassMaterial);
	}
	TArray<FCatPerch> P;
	TArray<FCatCameraShot> C;
	TArray<FCatLawn> Lawns;
	UCatWorldData::LoadFromFolder(UCatWorldData::DataFolder(), P, C, Lawns);
	UWorld* W = GetWorld();
	if (!W || Lawns.Num() == 0)
	{
		UE_LOG(LogCatSim, Warning, TEXT("LawnGrassManager: no lawns manifest"));
		return;
	}
	FRandomStream R(Seed);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(GrassScatter), true, this);
	Q.bReturnPhysicalMaterial = true;
	Q.bReturnFaceIndex = true;
	TArray<FTransform> Hero, Neighbor;
	int32 Total = 0;
	for (const FCatLawn& L : Lawns)
	{
		const FVector Size = L.Bounds.GetSize();
		const float AreaM2 = (Size.X * Size.Y) / 10000.f;
		const float Density = L.bHero ? HeroDensity : NeighborDensity;
		const float Spacing = 100.f / FMath::Sqrt(FMath::Max(0.1f, Density));
		for (float X = L.Bounds.Min.X + Spacing * 0.5f; X < L.Bounds.Max.X; X += Spacing)
		{
			for (float Y = L.Bounds.Min.Y + Spacing * 0.5f; Y < L.Bounds.Max.Y; Y += Spacing)
			{
				if (Total >= MaxInstances)
				{
					break;
				}
				const float Jx = X + R.FRandRange(-0.45f, 0.45f) * Spacing;
				const float Jy = Y + R.FRandRange(-0.45f, 0.45f) * Spacing;
				FHitResult Hit;
				const FVector From(Jx, Jy, L.Bounds.Max.Z + 150.f);
				const FVector To(Jx, Jy, L.Bounds.Min.Z - 60.f);
				if (!W->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Q) || !IsLawnHit(Hit))
				{
					continue;
				}
				const FQuat Align = FQuat::FindBetweenNormals(FVector::UpVector, FMath::Lerp(FVector::UpVector, Hit.ImpactNormal, 0.6f).GetSafeNormal());
				const FQuat Yaw(FVector::UpVector, R.FRandRange(0.f, TWO_PI));
				const float S = R.FRandRange(0.8f, 1.25f);
				const FVector Scale(S, S, S * R.FRandRange(0.75f, 1.35f));
				(L.bHero ? Hero : Neighbor).Add(FTransform(Align * Yaw, Hit.ImpactPoint - FVector(0, 0, 0.3f), Scale));
				++Total;
			}
		}
		UE_LOG(LogCatSim, Log, TEXT("  lawn %s (%.0f m2, hero=%d)"), *L.Name.ToString(), AreaM2, L.bHero ? 1 : 0);
	}
	HeroGrass->AddInstances(Hero, false, true);
	NeighborGrass->AddInstances(Neighbor, false, true);
	HeroGrass->BuildTreeIfOutdated(false, true);
	NeighborGrass->BuildTreeIfOutdated(false, true);
	UE_LOG(LogCatSim, Log, TEXT("LawnGrassManager: %d hero + %d neighbourhood tufts"), Hero.Num(), Neighbor.Num());
}

void ALawnGrassManager::BeginPlay()
{
	Super::BeginPlay();
	if (GetNumInstances() == 0)
	{
		Regenerate();
	}
	// the graphics level may already be Low when the map starts
	if (const UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this))
	{
		SetReducedDetail(G->GetQuality() == ECatQuality::Low && G->GetMode() == ECatRenderMode::LumenHWRT);
	}
}

void ALawnGrassManager::SetReducedDetail(bool bReduced)
{
	if (bReduced == bReducedDetail)
	{
		return;
	}
	bReducedDetail = bReduced;
	UHierarchicalInstancedStaticMeshComponent* const Lawns[2] = { HeroGrass.Get(), NeighborGrass.Get() };
	for (int32 I = 0; I < 2; ++I)
	{
		UHierarchicalInstancedStaticMeshComponent* H = Lawns[I];
		if (!H)
		{
			continue;
		}
		if (bReduced)
		{
			// each lawn's authored values (saved with the map) come back when the level goes up again
			FullCullStart[I] = H->InstanceStartCullDistance;
			FullCullEnd[I] = H->InstanceEndCullDistance;
			H->SetCullDistances(FullCullStart[I] / 2, FullCullEnd[I] / 2);
		}
		else
		{
			H->SetCullDistances(FullCullStart[I], FullCullEnd[I]);
		}
		H->SetCastShadow(!bReduced);
		H->SetVisibleInRayTracing(!bReduced);
	}
}

void ALawnGrassManager::Tick(float Dt)
{
	Super::Tick(Dt);
	WindTime += Dt;
	if (!CatWorldMPC)
	{
		return;
	}
	UWorld* W = GetWorld();
	UKismetMaterialLibrary::SetScalarParameterValue(W, CatWorldMPC, TEXT("WindTime"), WindTime);
	int32 I = 0;
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		for (const TWeakObjectPtr<ACatCharacter>& Cat : Ev->GetCats())
		{
			if (I >= 3) break;
			if (const ACatCharacter* C = Cat.Get())
			{
				const FVector Feet = C->GetActorLocation() - FVector(0, 0, C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
				const FName Param(*FString::Printf(TEXT("CatPos%d"), I));
				UKismetMaterialLibrary::SetVectorParameterValue(W, CatWorldMPC, Param, FLinearColor(Feet.X, Feet.Y, Feet.Z, 30.f));
				++I;
			}
		}
	}
	for (; I < 3; ++I)
	{
		const FName Param(*FString::Printf(TEXT("CatPos%d"), I));
		UKismetMaterialLibrary::SetVectorParameterValue(W, CatWorldMPC, Param, FLinearColor(0, 0, -100000.f, 0.f));
	}
}
