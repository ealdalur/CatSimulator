#include "CatInstancedGroup.h"
#include "CatTypes.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"

ACatInstancedGroup::ACatInstancedGroup()
{
	PrimaryActorTick.bCanEverTick = false;
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;
}

UInstancedStaticMeshComponent* ACatInstancedGroup::AddInstancedMesh(UStaticMesh* Mesh, const TArray<FTransform>& Transforms, const TArray<float>& CustomData,
	int32 NumCustomFloats, bool bCollision, float CullDistance)
{
	if (!Mesh || Transforms.Num() == 0)
	{
		return nullptr;
	}
	const FName Name = MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(*FString::Printf(TEXT("ISM_%s"), *Mesh->GetName())));
	UInstancedStaticMeshComponent* ISM = NewObject<UInstancedStaticMeshComponent>(this, Name, RF_Transactional);
	ISM->SetMobility(EComponentMobility::Static);
	ISM->SetupAttachment(RootComponent);
	ISM->SetStaticMesh(Mesh);
	ISM->NumCustomDataFloats = FMath::Max(0, NumCustomFloats);
	ISM->SetCollisionEnabled(bCollision ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
	if (bCollision)
	{
		ISM->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	}
	ISM->SetCanEverAffectNavigation(bCollision);
	ISM->bVisibleInRayTracing = true;
	ISM->bEvaluateWorldPositionOffset = false;
	if (CullDistance > 0.f)
	{
		ISM->InstanceStartCullDistance = (int32)(CullDistance * 0.85f);
		ISM->InstanceEndCullDistance = (int32)CullDistance;
	}
	AddInstanceComponent(ISM);
	ISM->RegisterComponent();
	ISM->AddInstances(Transforms, false, true);
	if (ISM->NumCustomDataFloats > 0 && CustomData.Num() >= Transforms.Num() * ISM->NumCustomDataFloats)
	{
		for (int32 I = 0; I < Transforms.Num(); ++I)
		{
			TArrayView<const float> Slice(CustomData.GetData() + I * ISM->NumCustomDataFloats, ISM->NumCustomDataFloats);
			ISM->SetCustomData(I, Slice, I == Transforms.Num() - 1);
		}
	}
	Groups.Add(ISM);
	return ISM;
}

int32 ACatInstancedGroup::GetTotalInstances() const
{
	int32 N = 0;
	for (const UInstancedStaticMeshComponent* G : Groups)
	{
		N += G ? G->GetInstanceCount() : 0;
	}
	return N;
}
