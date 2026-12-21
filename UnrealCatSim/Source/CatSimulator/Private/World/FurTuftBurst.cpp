#include "FurTuftBurst.h"
#include "CatTypes.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "UObject/ConstructorHelpers.h"

int32 AFurTuftBurst::NumBurstsSpawned = 0;

AFurTuftBurst::AFurTuftBurst()
{
	PrimaryActorTick.bCanEverTick = true;
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	auto MakeSet = [&](const TCHAR* Name)
	{
		UInstancedStaticMeshComponent* I = CreateDefaultSubobject<UInstancedStaticMeshComponent>(Name);
		I->SetupAttachment(Root);
		I->SetUsingAbsoluteLocation(true);
		I->SetUsingAbsoluteRotation(true);
		I->SetUsingAbsoluteScale(true);
		I->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		I->SetCastShadow(true);
		I->bCastDynamicShadow = true;
		I->SetMobility(EComponentMobility::Movable);
		I->NumCustomDataFloats = 0;
		if (Sphere.Succeeded())
		{
			I->SetStaticMesh(Sphere.Object);
		}
		return I;
	};
	SetA = MakeSet(TEXT("TuftsA"));
	SetB = MakeSet(TEXT("TuftsB"));
	PrimaryActorTick.bStartWithTickEnabled = false;
	SetHidden(true);
}

AFurTuftBurst* AFurTuftBurst::SpawnIdle(UWorld* World)
{
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	P.ObjectFlags |= RF_Transient;
	AFurTuftBurst* B = World->SpawnActor<AFurTuftBurst>(AFurTuftBurst::StaticClass(), FTransform(FVector(0, 0, -50000.f)), P);
	if (B)
	{
		B->MakeMaterials();
		B->Release();
	}
	return B;
}

void AFurTuftBurst::Prewarm(UWorld* World, int32 Num)
{
	if (!World)
	{
		return;
	}
	int32 Have = 0;
	for (TActorIterator<AFurTuftBurst> It(World); It; ++It)
	{
		++Have;
	}
	for (int32 I = Have; I < Num; ++I)
	{
		SpawnIdle(World);
	}
}

void AFurTuftBurst::MakeMaterials()
{
	if (MatA)
	{
		return;
	}
	UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/FX/M_FurTuft.M_FurTuft"), nullptr, LOAD_Quiet | LOAD_NoWarn);
	if (!Base)
	{
		Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	}
	if (Base)
	{
		MatA = UMaterialInstanceDynamic::Create(Base, this);
		MatB = UMaterialInstanceDynamic::Create(Base, this);
		SetA->SetMaterial(0, MatA);
		SetB->SetMaterial(0, MatB);
	}
}

FString AFurTuftBurst::DebugState() const
{
	return FString::Printf(TEXT("%s busy %d hidden %d tick %d A %d inst proxy %d vis %d | B %d inst proxy %d vis %d at %s"), *GetName(), bBusy, IsHidden(), IsActorTickEnabled(),
		SetA->GetInstanceCount(), SetA->SceneProxy != nullptr, SetA->IsVisible(), SetB->GetInstanceCount(), SetB->SceneProxy != nullptr, SetB->IsVisible(), *GetActorLocation().ToCompactString());
}

void AFurTuftBurst::Release()
{
	bBusy = false;
	Tufts.Reset();
	SetA->ClearInstances();
	SetB->ClearInstances();
	SetActorHiddenInGame(true);
	SetActorTickEnabled(false);
}

void AFurTuftBurst::Spawn(UWorld* World, const FVector& Location, const FVector& Direction, const FLinearColor& ColorA, const FLinearColor& ColorB, int32 Count)
{
	if (!World || Count <= 0)
	{
		return;
	}
	++NumBurstsSpawned;
	static TWeakObjectPtr<UNiagaraSystem> CachedNS;
	static bool bLookedUp = false;
	if (!bLookedUp)
	{
		bLookedUp = true;
		CachedNS = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/FX/NS_FurTufts.NS_FurTufts"), nullptr, LOAD_Quiet | LOAD_NoWarn);
	}
	if (UNiagaraSystem* NS = CachedNS.Get())
	{
		if (UNiagaraComponent* NC = UNiagaraFunctionLibrary::SpawnSystemAtLocation(World, NS, Location, Direction.Rotation()))
		{
			NC->SetVariableLinearColor(TEXT("User.ColorA"), ColorA);
			NC->SetVariableLinearColor(TEXT("User.ColorB"), ColorB);
			NC->SetVariableInt(TEXT("User.Count"), Count);
			NC->SetVariableVec3(TEXT("User.Direction"), Direction);
			return;
		}
	}
	// reuse an idle burst (prewarmed during loading); spawn one only if every burst is in the air
	AFurTuftBurst* B = nullptr;
	for (TActorIterator<AFurTuftBurst> It(World); It; ++It)
	{
		if (!It->bBusy)
		{
			B = *It;
			break;
		}
	}
	if (!B)
	{
		B = SpawnIdle(World);
	}
	if (B)
	{
		B->SetActorLocation(Location);
		B->Init(Direction, ColorA, ColorB, Count);
	}
}

void AFurTuftBurst::Init(const FVector& Direction, const FLinearColor& A, const FLinearColor& B, int32 Count)
{
	MakeMaterials();
	if (MatA && MatB)
	{
		MatA->SetVectorParameterValue(TEXT("Color"), A);
		MatB->SetVectorParameterValue(TEXT("Color"), B);
	}
	SetA->ClearInstances();
	SetB->ClearInstances();
	Tufts.Reset();
	Age = 0.f;
	FloorZ = -1.0e9f;
	bBusy = true;
	SetActorHiddenInGame(false);
	SetActorTickEnabled(true);
	const FVector O = GetActorLocation();
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(FurFloor), false);
	if (GetWorld()->LineTraceSingleByChannel(Hit, O, O - FVector(0, 0, 400.f), ECC_Visibility, Q))
	{
		FloorZ = Hit.ImpactPoint.Z;
	}
	const FVector Dir = Direction.IsNearlyZero() ? FVector::UpVector : Direction.GetSafeNormal();
	for (int32 I = 0; I < Count; ++I)
	{
		FTuft T;
		T.P = O + FMath::VRand() * 3.f;
		const FVector Cone = FMath::VRandCone(Dir, FMath::DegreesToRadians(55.f));
		T.V = Cone * FMath::FRandRange(90.f, 260.f) + FVector(0, 0, FMath::FRandRange(20.f, 90.f));
		T.R = FRotator(FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f));
		T.W = FRotator(FMath::FRandRange(-500.f, 500.f), FMath::FRandRange(-500.f, 500.f), FMath::FRandRange(-500.f, 500.f));
		T.MaxLife = FMath::FRandRange(1.6f, 3.2f);
		T.Life = 0.f;
		T.Phase = FMath::FRandRange(0.f, 6.28f);
		T.Size = FMath::FRandRange(0.6f, 1.2f);
		T.Set = (I % 3 == 2) ? 1 : 0;
		T.bLanded = false;
		Tufts.Add(T);
	}
	// one batched add per set (no per-instance navigation / render updates)
	TArray<FTransform> XA, XB;
	TArray<int32> Slot;
	for (const FTuft& T : Tufts)
	{
		TArray<FTransform>& X = T.Set ? XB : XA;
		Slot.Add(X.Num());
		X.Add(FTransform(T.R, T.P, FVector(0.03f, 0.012f, 0.012f) * T.Size));
	}
	SetA->AddInstances(XA, false, true, false);
	SetB->AddInstances(XB, false, true, false);
	for (int32 I = 0; I < Tufts.Num(); ++I)
	{
		Tufts[I].Instance = Slot[I];
	}
}

void AFurTuftBurst::Tick(float Dt)
{
	Super::Tick(Dt);
	Age += Dt;
	const float Drag = 3.2f;
	for (FTuft& T : Tufts)
	{
		T.Life += Dt;
		if (!T.bLanded)
		{
			T.V.Z -= 380.f * Dt;
			T.V *= FMath::Exp(-Drag * Dt);
			// fluffy flutter
			const float Fl = FMath::Sin(T.Life * 9.f + T.Phase);
			T.V += FVector(FMath::Cos(T.Phase) * Fl, FMath::Sin(T.Phase) * Fl, 0.f) * 60.f * Dt;
			T.V.Z = FMath::Max(T.V.Z, -70.f); // terminal velocity of a tuft
			T.P += T.V * Dt;
			T.R += T.W * Dt;
			if (T.P.Z <= FloorZ + 0.6f)
			{
				T.P.Z = FloorZ + 0.6f;
				T.bLanded = true;
				T.R.Pitch = 0.f;
				T.R.Roll = 0.f;
			}
		}
		const float Fade = 1.f - FMath::Clamp((T.Life - (T.MaxLife - 0.5f)) / 0.5f, 0.f, 1.f);
		const FVector Scale = FVector(0.03f, 0.012f, 0.012f) * T.Size * FMath::Max(0.001f, Fade);
		(T.Set ? SetB : SetA)->UpdateInstanceTransform(T.Instance, FTransform(T.R, T.P, Scale), true, false, true);
	}
	// incremental instance updates only (an explicit MarkRenderStateDirty rebuilt both render proxies every frame)
	if (Age > 3.4f)
	{
		Release();
	}
}
