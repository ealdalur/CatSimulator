#include "CatGameMode.h"
#include "CatCharacter.h"
#include "CatPlayerController.h"
#include "CatProfileDataAsset.h"
#include "CatWorldData.h"
#include "CatNavJumpLinkBuilder.h"
#include "RoborockVacuum.h"
#include "LawnGrassManager.h"
#include "CatSelectionSubsystem.h"
#include "CatVerificationRunner.h"
#include "EngineUtils.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

ACatGameMode::ACatGameMode()
{
	PlayerControllerClass = ACatPlayerController::StaticClass();
	DefaultPawnClass = nullptr;
	bStartPlayersAsSpectators = false;
}

ACatCharacter* ACatGameMode::SpawnCat(UWorld* World, ECatId Id, const FTransform& Where)
{
	ACatCharacter* C = World->SpawnActorDeferred<ACatCharacter>(ACatCharacter::StaticClass(), Where, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn);
	if (!C)
	{
		return nullptr;
	}
	C->CatId = Id;
	const FString Name = CatClips::CatName(Id);
	C->Profile = LoadObject<UCatProfileDataAsset>(nullptr, *FString::Printf(TEXT("/Game/Characters/Cats/%s/DA_%s.DA_%s"), *Name, *Name, *Name));
	C->FinishSpawning(Where);
	return C;
}

void ACatGameMode::EnsureWorldActors()
{
	UWorld* W = GetWorld();
	TSet<ECatId> Present;
	for (TActorIterator<ACatCharacter> It(W); It; ++It)
	{
		Present.Add(It->CatId);
	}
	FVector Anchor(900.f, -820.f, 30.f);
	for (TActorIterator<ACatSelectionStage> It(W); It; ++It)
	{
		Anchor = It->GetActorLocation() + FVector(0, 0, 20.f);
		break;
	}
	const ECatId All[] = { ECatId::Cheezit, ECatId::Oreo, ECatId::Tokoyami };
	for (int32 I = 0; I < 3; ++I)
	{
		if (!Present.Contains(All[I]))
		{
			SpawnCat(W, All[I], FTransform(FRotator::ZeroRotator, Anchor + FVector(0.f, (I - 1) * 65.f, 0.f)));
		}
	}
	if (!TActorIterator<ACatNavJumpLinkBuilder>(W))
	{
		W->SpawnActor<ACatNavJumpLinkBuilder>(ACatNavJumpLinkBuilder::StaticClass(), FTransform::Identity);
	}
	if (!TActorIterator<ARoborockVacuum>(W))
	{
		FVector Spawn(837.f, -984.f, 10.f);
		if (const UCatWorldData* D = UCatWorldData::Get(this))
		{
			Spawn = D->RoborockSpawn;
		}
		W->SpawnActor<ARoborockVacuum>(ARoborockVacuum::StaticClass(), FTransform(FRotator(0.f, 90.f, 0.f), Spawn + FVector(0, 0, 6.f)));
	}
	if (!TActorIterator<ALawnGrassManager>(W))
	{
		FActorSpawnParameters P;
		P.bDeferConstruction = true;
		if (ALawnGrassManager* G = W->SpawnActor<ALawnGrassManager>(ALawnGrassManager::StaticClass(), FTransform::Identity, P))
		{
			G->TuftMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/World/Grass/SM_GrassTuft.SM_GrassTuft"), nullptr, LOAD_Quiet | LOAD_NoWarn);
			G->GrassMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/World/Grass/M_GrassTuft.M_GrassTuft"), nullptr, LOAD_Quiet | LOAD_NoWarn);
			G->CatWorldMPC = LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/World/MPC_CatWorld.MPC_CatWorld"), nullptr, LOAD_Quiet | LOAD_NoWarn);
			G->FinishSpawning(FTransform::Identity);
		}
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("CatVerify")))
	{
		W->SpawnActor<ACatVerificationRunner>(ACatVerificationRunner::StaticClass(), FTransform::Identity);
	}
}

void ACatGameMode::StartPlay()
{
	EnsureWorldActors();
	Super::StartPlay();
}

void ACatGameMode::RestartPlayer(AController* NewPlayer)
{
	// No default pawn: the selection screen possesses the chosen cat.
}
