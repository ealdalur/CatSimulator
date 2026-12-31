#include "CatStairRamps.h"
#include "CatTypes.h"
#include "CatWorldData.h"
#include "Components/BoxComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	FVector JVec(const TSharedPtr<FJsonObject>& O, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* A;
		if (O.IsValid() && O->TryGetArrayField(Field, A) && A->Num() >= 3)
		{
			return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		}
		return FVector::ZeroVector;
	}
}

UCatStairRampSubsystem* UCatStairRampSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UCatStairRampSubsystem>() : nullptr;
}

void UCatStairRampSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Load();
}

void UCatStairRampSubsystem::Load()
{
	UWorld* W = GetWorld();
	const FString Path = FPaths::Combine(UCatWorldData::DataFolder(), TEXT("stairs_manifest.json"));
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (!W || !FFileHelper::LoadFileToString(Text, *Path) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		UE_LOG(LogCatSim, Warning, TEXT("Stair ramps: no %s - cats step the stairs with the capsule alone"), *Path);
		return;
	}
	FActorSpawnParameters SP;
	SP.Name = TEXT("CatStairRamps");
	SP.ObjectFlags |= RF_Transient;
	Holder = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SP);
	if (!Holder)
	{
		return;
	}
	USceneComponent* RootComp = NewObject<USceneComponent>(Holder, TEXT("Root"));
	Holder->SetRootComponent(RootComp);
	RootComp->RegisterComponent();
	for (const TSharedPtr<FJsonValue>& V : Root->GetArrayField(TEXT("flights")))
	{
		const TSharedPtr<FJsonObject> O = V->AsObject();
		const TSharedPtr<FJsonObject> R = O->GetObjectField(TEXT("ramp"));
		FCatStairFlight F;
		F.Name = O->GetStringField(TEXT("name"));
		F.Treads = (int32)O->GetNumberField(TEXT("treads"));
		F.RiseCm = (float)O->GetNumberField(TEXT("rise_cm"));
		F.RunCm = (float)O->GetNumberField(TEXT("run_cm"));
		F.SlopeDeg = (float)O->GetNumberField(TEXT("slope_deg"));
		F.Bottom = JVec(O, TEXT("bottom_ue"));
		F.Top = JVec(O, TEXT("top_ue"));
		F.UpDir = JVec(O, TEXT("up_dir_ue")).GetSafeNormal2D();
		F.RampCenter = JVec(R, TEXT("center_ue"));
		const TArray<TSharedPtr<FJsonValue>>& Q = R->GetArrayField(TEXT("quat"));
		F.RampQuat = FQuat(Q[0]->AsNumber(), Q[1]->AsNumber(), Q[2]->AsNumber(), Q[3]->AsNumber()).GetNormalized();
		F.RampExtent = JVec(R, TEXT("extent_cm"));

		UBoxComponent* B = NewObject<UBoxComponent>(Holder, *FString::Printf(TEXT("Ramp_%d"), Flights.Num()));
		B->SetupAttachment(RootComp);
		B->SetBoxExtent(F.RampExtent, false);
		B->SetWorldLocationAndRotation(F.RampCenter, F.RampQuat);
		B->SetMobility(EComponentMobility::Static);
		B->SetCollisionObjectType(ECC_WorldStatic);
		B->SetCollisionResponseToAllChannels(ECR_Ignore);
		B->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block); // the cats' capsules (CatPawn profile: object type Pawn)
		B->SetGenerateOverlapEvents(false);
		B->SetCanEverAffectNavigation(false);
		B->CanCharacterStepUpOn = ECB_Yes;
		// walkable a little past the flight's own slope (the neighbourhood's run 43-52 degrees; the default limit is 50)
		B->SetWalkableSlopeOverride(FWalkableSlopeOverride(WalkableSlope_Increase, FMath::Min(F.SlopeDeg + 8.f, 65.f)));
		B->SetHiddenInGame(true);
		B->RegisterComponent();
		Holder->AddInstanceComponent(B);
		Ramps.Add(B);
		Flights.Add(F);
	}
	Applied = -1;
	ApplyEnabled(CatMotion::FixesEnabled());
	UE_LOG(LogCatSim, Log, TEXT("Stair ramps: %d flights from %s"), Flights.Num(), *Path);
}

void UCatStairRampSubsystem::ApplyEnabled(bool bOn)
{
	if (Applied == (bOn ? 1 : 0))
	{
		return;
	}
	Applied = bOn ? 1 : 0;
	for (UBoxComponent* B : Ramps)
	{
		if (B)
		{
			B->SetCollisionEnabled(bOn ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
		}
	}
}

void UCatStairRampSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Ramps.Num() > 0)
	{
		ApplyEnabled(CatMotion::FixesEnabled());
	}
}
