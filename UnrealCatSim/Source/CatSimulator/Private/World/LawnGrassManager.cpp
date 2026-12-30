#include "LawnGrassManager.h"
#include "CatWorldData.h"
#include "CatEventSubsystem.h"
#include "CatCharacter.h"
#include "CatGraphicsSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "EngineUtils.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "PhysicalMaterials/PhysicalMaterial.h"

// Live height of the tiled source blades: MPC_CatWorld.GrassHeight scales them up from their roots in the grass
// material's world-position offset (1 = the Blender blades' own height).
static TAutoConsoleVariable<float> CVarGrassHeight(TEXT("cat.grass.Height"), 1.f,
	TEXT("Grass blade height relative to the Blender source blades (1 = as modelled)."), ECVF_Default);

// Tuning without a rebuild (the lawn grass of every ALawnGrassManager in the world)
static void ForEachPatch(UWorld* W, TFunctionRef<void(UHierarchicalInstancedStaticMeshComponent*)> Fn)
{
	for (TActorIterator<ALawnGrassManager> It(W); It; ++It)
	{
		for (UHierarchicalInstancedStaticMeshComponent* H : It->PatchComponents)
		{
			if (H)
			{
				Fn(H);
			}
		}
	}
}
static FAutoConsoleCommandWithWorldAndArgs CmdGrassCull(TEXT("cat.grass.Cull"),
	TEXT("cat.grass.Cull <cm>: grass draw distance (fades out over its last 20 %)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		const int32 End = A.Num() ? FCString::Atoi(*A[0]) : 6000;
		ForEachPatch(W, [End](UHierarchicalInstancedStaticMeshComponent* H) { H->SetCullDistances((int32)(End * 0.8f), End); });
	}));
static FAutoConsoleCommandWithWorldAndArgs CmdGrassRT(TEXT("cat.grass.RT"),
	TEXT("cat.grass.RT 0|1: grass in the ray-tracing scene (ray-traced sun shadows, Lumen, reflections)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		const bool bOn = !A.Num() || FCString::Atoi(*A[0]) != 0;
		ForEachPatch(W, [bOn](UHierarchicalInstancedStaticMeshComponent* H) { H->SetVisibleInRayTracing(bOn); });
	}));
static FAutoConsoleCommandWithWorldAndArgs CmdGrassShadows(TEXT("cat.grass.Shadows"),
	TEXT("cat.grass.Shadows 0|1: grass casts shadows."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		const bool bOn = !A.Num() || FCString::Atoi(*A[0]) != 0;
		ForEachPatch(W, [bOn](UHierarchicalInstancedStaticMeshComponent* H) { H->SetCastShadow(bOn); });
	}));

ALawnGrassManager::ALawnGrassManager()
{
	PrimaryActorTick.bCanEverTick = true;
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;
}

UHierarchicalInstancedStaticMeshComponent* ALawnGrassManager::MakePatchComponent(UStaticMesh* Mesh, UMaterialInterface* Material, int32 Index)
{
	UHierarchicalInstancedStaticMeshComponent* H = NewObject<UHierarchicalInstancedStaticMeshComponent>(this,
		*FString::Printf(TEXT("Grass_%02d_%s"), Index, Mesh ? *Mesh->GetName() : TEXT("None")), RF_Transactional);
	H->SetMobility(EComponentMobility::Static);
	H->SetupAttachment(RootComponent);
	H->SetStaticMesh(Mesh);
	if (Material)
	{
		H->SetMaterial(0, Material);
	}
	H->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	H->SetCanEverAffectNavigation(false);
	H->SetCastShadow(true);
	H->bCastDynamicShadow = true;
	H->InstanceStartCullDistance = (int32)(CullDistance * 0.8f);
	H->InstanceEndCullDistance = (int32)CullDistance;
	H->bEvaluateWorldPositionOffsetInRayTracing = false;
	H->bVisibleInRayTracing = true;
	H->bAffectDistanceFieldLighting = false;
	H->bUseAsOccluder = false;
	H->SetGenerateOverlapEvents(false);
	AddInstanceComponent(H);
	H->RegisterComponent();
	return H;
}

int32 ALawnGrassManager::GetNumInstances() const
{
	int32 N = 0;
	for (const UHierarchicalInstancedStaticMeshComponent* H : PatchComponents)
	{
		N += H ? H->GetInstanceCount() : 0;
	}
	return N;
}

int32 ALawnGrassManager::LawnFamily(const FHitResult& Hit, int32 Prefer) const
{
	if (Hit.ImpactNormal.Z < 0.5f)
	{
		return INDEX_NONE;
	}
	UPrimitiveComponent* C = Hit.GetComponent();
	if (!C)
	{
		return INDEX_NONE;
	}
	int32 Section = 0;
	const UMaterialInterface* M = C->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Section);
	if (!M)
	{
		// no face index (a simple-collision hit): the surface's physical material, which the lawn materials set
		const UPhysicalMaterial* PM = Hit.PhysMaterial.Get();
		auto Has = [PM](const FLawnGrassFamily& Fam)
		{
			return PM && Fam.Surfaces.ContainsByPredicate([PM](const UMaterialInterface* S) { return S && S->GetPhysicalMaterial() == PM; });
		};
		if (Families.IsValidIndex(Prefer) && Has(Families[Prefer]))
		{
			return Prefer;
		}
		return Families.IndexOfByPredicate(Has);
	}
	for (int32 F = 0; F < Families.Num(); ++F)
	{
		for (const UMaterialInterface* S : Families[F].Surfaces)
		{
			if (S && (S == M || M->GetName() == S->GetName()))
			{
				return F;
			}
		}
	}
	return INDEX_NONE;
}

void ALawnGrassManager::Regenerate()
{
	for (UHierarchicalInstancedStaticMeshComponent* H : PatchComponents)
	{
		if (H)
		{
			RemoveInstanceComponent(H);
			H->DestroyComponent();
		}
	}
	PatchComponents.Reset();
	TArray<FCatPerch> P;
	TArray<FCatCameraShot> C;
	TArray<FCatLawn> Lawns;
	UCatWorldData::LoadFromFolder(UCatWorldData::DataFolder(), P, C, Lawns);
	UWorld* W = GetWorld();
	if (!W || Lawns.Num() == 0 || Families.Num() == 0)
	{
		UE_LOG(LogCatSim, Warning, TEXT("LawnGrassManager: %d lawns, %d grass families - nothing to tile"), Lawns.Num(), Families.Num());
		return;
	}
	// one HISM per patch mesh: [family][0..n-1 full, n.. edge]
	TArray<TArray<UHierarchicalInstancedStaticMeshComponent*>> Full, Edge;
	TArray<TArray<TArray<FTransform>>> FullXf, EdgeXf;
	for (const FLawnGrassFamily& Fam : Families)
	{
		TArray<UHierarchicalInstancedStaticMeshComponent*>& F = Full.AddDefaulted_GetRef();
		TArray<UHierarchicalInstancedStaticMeshComponent*>& E = Edge.AddDefaulted_GetRef();
		for (UStaticMesh* M : Fam.Patches)
		{
			F.Add(PatchComponents.Add_GetRef(MakePatchComponent(M, Fam.Material, PatchComponents.Num())));
		}
		for (UStaticMesh* M : Fam.EdgePatches)
		{
			E.Add(PatchComponents.Add_GetRef(MakePatchComponent(M, Fam.Material, PatchComponents.Num())));
		}
		FullXf.AddDefaulted_GetRef().SetNum(F.Num());
		EdgeXf.AddDefaulted_GetRef().SetNum(E.Num());
	}
	const double T0 = FPlatformTime::Seconds();
	const bool bRegion = RegionExtent.X > 0.f && RegionExtent.Y > 0.f;
	const FBox Region = FBox(RegionCenter - RegionExtent, RegionCenter + RegionExtent);
	FRandomStream R(Seed);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(GrassScatter), true, this);
	Q.bReturnFaceIndex = true;
	Q.bReturnPhysicalMaterial = true;
	// world-aligned cells, so neighbouring lawns (and the overlap of their bounds) tile as one
	TArray<TSet<FIntPoint>> Done;
	Done.SetNum(Families.Num());
	int32 Total = 0, NumFull = 0, NumEdge = 0;
	int32 Current = INDEX_NONE;
	auto Trace = [&](float X, float Y, const FCatLawn& L, FHitResult& Hit) -> int32
	{
		const FVector From(X, Y, L.Bounds.Max.Z + 150.f);
		const FVector To(X, Y, L.Bounds.Min.Z - 60.f);
		return W->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Q) ? LawnFamily(Hit, Current) : INDEX_NONE;
	};
	auto Place = [&](const FHitResult& Hit, int32 Variants) -> TPair<int32, FTransform>
	{
		const FQuat Align = FQuat::FindBetweenNormals(FVector::UpVector, Hit.ImpactNormal);
		const FQuat Yaw(FVector::UpVector, HALF_PI * R.RandRange(0, 3));
		const float Z = R.FRandRange(0.9f, 1.1f);
		return TPair<int32, FTransform>(R.RandRange(0, FMath::Max(0, Variants - 1)),
			FTransform(Align * Yaw, Hit.ImpactPoint - FVector(0, 0, 0.2f), FVector(1.f, 1.f, Z)));
	};
	for (const FCatLawn& Src : Lawns)
	{
		const int32 F = Families.IndexOfByPredicate([&Src](const FLawnGrassFamily& X) { return X.Name == Src.Family; });
		if (F == INDEX_NONE || Full[F].Num() == 0)
		{
			continue;
		}
		FCatLawn L = Src;
		if (bRegion)
		{
			const FBox In(FVector(L.Bounds.Min.X, L.Bounds.Min.Y, Region.Min.Z), FVector(L.Bounds.Max.X, L.Bounds.Max.Y, Region.Max.Z));
			if (!In.Intersect(Region))
			{
				continue;
			}
			const FBox O = In.Overlap(Region);
			L.Bounds = FBox(FVector(O.Min.X, O.Min.Y, L.Bounds.Min.Z), FVector(O.Max.X, O.Max.Y, L.Bounds.Max.Z));
		}
		Current = F;
		const float S = Families[F].PatchSize;
		const int32 X0 = FMath::FloorToInt(L.Bounds.Min.X / S), X1 = FMath::FloorToInt(L.Bounds.Max.X / S);
		const int32 Y0 = FMath::FloorToInt(L.Bounds.Min.Y / S), Y1 = FMath::FloorToInt(L.Bounds.Max.Y / S);
		const int32 Before = Total;
		for (int32 IX = X0; IX <= X1 && Total < MaxInstances; ++IX)
		{
			for (int32 IY = Y0; IY <= Y1 && Total < MaxInstances; ++IY)
			{
				// cells are shared by overlapping lawn bounds: one that got a patch is done
				if (Done[F].Contains(FIntPoint(IX, IY)))
				{
					continue;
				}
				const float CX = (IX + 0.5f) * S, CY = (IY + 0.5f) * S;
				// a full patch where its centre and corners (2 cm in) are all this family's lawn
				FHitResult Centre;
				const bool bCentre = Trace(CX, CY, L, Centre) == F;
				bool bAll = bCentre;
				const float In = S * 0.5f - 2.f;
				for (int32 K = 0; K < 4 && bAll; ++K)
				{
					FHitResult H;
					bAll = Trace(CX + (K & 1 ? In : -In), CY + (K & 2 ? In : -In), L, H) == F;
				}
				if (bAll)
				{
					const TPair<int32, FTransform> X = Place(Centre, Full[F].Num());
					FullXf[F][X.Key].Add(X.Value);
					Done[F].Add(FIntPoint(IX, IY));
					++Total;
					++NumFull;
					continue;
				}
				// along an edge: quarter patches where their own centre is lawn
				if (Edge[F].Num() == 0)
				{
					continue;
				}
				for (int32 K = 0; K < 4; ++K)
				{
					FHitResult H;
					if (Trace(CX + (K & 1 ? S : -S) * 0.25f, CY + (K & 2 ? S : -S) * 0.25f, L, H) == F)
					{
						const TPair<int32, FTransform> X = Place(H, Edge[F].Num());
						EdgeXf[F][X.Key].Add(X.Value);
						Done[F].Add(FIntPoint(IX, IY));
						++Total;
						++NumEdge;
					}
				}
			}
		}
		UE_LOG(LogCatSim, Log, TEXT("  lawn %s (%s, %d patches)"), *L.Name.ToString(), *L.Family.ToString(), Total - Before);
	}
	for (int32 F = 0; F < Families.Num(); ++F)
	{
		for (int32 V = 0; V < Full[F].Num(); ++V)
		{
			Full[F][V]->AddInstances(FullXf[F][V], false, true);
		}
		for (int32 V = 0; V < Edge[F].Num(); ++V)
		{
			Edge[F][V]->AddInstances(EdgeXf[F][V], false, true);
		}
	}
	for (UHierarchicalInstancedStaticMeshComponent* H : PatchComponents)
	{
		H->BuildTreeIfOutdated(false, true);
	}
	UE_LOG(LogCatSim, Display, TEXT("LawnGrassManager: %d patches (%d full, %d edge) in %d components, %.1f s%s"), Total, NumFull, NumEdge,
		PatchComponents.Num(), FPlatformTime::Seconds() - T0, Total >= MaxInstances ? TEXT(" - MaxInstances reached") : TEXT(""));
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
	const int32 End = (int32)(bReduced ? CullDistance * 0.5f : CullDistance);
	for (UHierarchicalInstancedStaticMeshComponent* H : PatchComponents)
	{
		if (!H)
		{
			continue;
		}
		H->SetCullDistances((int32)(End * 0.8f), End);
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
	UKismetMaterialLibrary::SetScalarParameterValue(W, CatWorldMPC, TEXT("GrassHeight"), FMath::Max(0.05f, CVarGrassHeight.GetValueOnGameThread()));
	int32 I = 0;
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		for (const TWeakObjectPtr<ACatCharacter>& Cat : Ev->GetCats())
		{
			if (I >= 3) break;
			if (const ACatCharacter* Cc = Cat.Get())
			{
				const FVector Feet = Cc->GetActorLocation() - FVector(0, 0, Cc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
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
