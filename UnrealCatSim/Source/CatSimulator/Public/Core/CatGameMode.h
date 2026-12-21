// Game mode for /Game/Maps/MainHouse7931: guarantees the three resident cats and the world helpers exist,
// leaves the player pawn-less until the selection screen confirms a cat.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "CatTypes.h"
#include "CatGameMode.generated.h"

class ACatCharacter;

UCLASS()
class CATSIMULATOR_API ACatGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ACatGameMode();

	virtual void StartPlay() override;
	virtual void RestartPlayer(AController* NewPlayer) override;

	static ACatCharacter* SpawnCat(UWorld* World, ECatId Id, const FTransform& Where);

private:
	void EnsureWorldActors();
};
