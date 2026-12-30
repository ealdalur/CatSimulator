// Runtime access to the exporter manifests staged in Content/Data (perches, cameras, eggs, lighting, lawns).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "CatTypes.h"
#include "CatWorldData.generated.h"

USTRUCT(BlueprintType)
struct FCatPerch
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly) FName Id;
	UPROPERTY(BlueprintReadOnly) FName Kind;
	UPROPERTY(BlueprintReadOnly) TArray<ECatId> Cats;
	UPROPERTY(BlueprintReadOnly) FVector Top = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly) FVector2D Extent = FVector2D(40, 40);
};

USTRUCT(BlueprintType)
struct FCatCameraShot
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly) FName Name;
	UPROPERTY(BlueprintReadOnly) FVector Position = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly) FVector Forward = FVector::ForwardVector;
	UPROPERTY(BlueprintReadOnly) FVector Up = FVector::UpVector;
	UPROPERTY(BlueprintReadOnly) float HFovDeg = 60.f;
	UPROPERTY(BlueprintReadOnly) float EvExposure = 0.f;
	UPROPERTY(BlueprintReadOnly) bool bOutdoor = false;
	UPROPERTY(BlueprintReadOnly) FIntPoint Aspect = FIntPoint(1600, 1200);
};

USTRUCT(BlueprintType)
struct FCatLawn
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly) FName Name;
	UPROPERTY(BlueprintReadOnly) bool bHero = false;
	/** The grass family (FLawnGrassFamily::Name) whose blades grow on it. */
	UPROPERTY(BlueprintReadOnly) FName Family;
	UPROPERTY(BlueprintReadOnly) FBox Bounds = FBox(ForceInit);
};

UCLASS()
class CATSIMULATOR_API UCatWorldData : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	static UCatWorldData* Get(const UObject* WorldContext);
	/** Load manifests from an explicit folder (used by editor tooling without a game instance). */
	static bool LoadFromFolder(const FString& Folder, TArray<FCatPerch>& OutPerches, TArray<FCatCameraShot>& OutCams, TArray<FCatLawn>& OutLawns);
	static FString DataFolder();

	const TArray<FCatPerch>& GetPerches() const { return Perches; }
	const TArray<FCatCameraShot>& GetCameras() const { return Cameras; }
	const TArray<FCatLawn>& GetLawns() const { return Lawns; }
	const FCatCameraShot* FindCamera(const FString& Prefix) const;
	const FCatPerch* FindPerch(FName Id) const;

	/** Sun / sky calibration from lighting_manifest.json. */
	FVector SunRayDirection = FVector(0.8252f, -0.1550f, -0.5431f);
	FLinearColor SunColor = FLinearColor(1.f, 0.855f, 0.675f);
	float SunAngleDeg = 1.15f;
	float SunStrengthBlender = 29.f;
	FVector RoborockSpawn = FVector(837.f, -984.f, 10.f);
	bool bLoaded = false;

private:
	TArray<FCatPerch> Perches;
	TArray<FCatCameraShot> Cameras;
	TArray<FCatLawn> Lawns;
};
