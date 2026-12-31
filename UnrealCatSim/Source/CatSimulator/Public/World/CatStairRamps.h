// Invisible ramps over every stair flight (Content/Data/stairs_manifest.json, found by the exporter from the geometry), for
// the cats' movement capsule only: it walks the nosing line instead of stepping 20 cm risers on 17-24 cm treads, while paw
// IK and body tilt (Visibility traces) still see the real steps and the camera ignores the ramps. cat.MotionFixes 0
// turns their collision off.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CatStairRamps.generated.h"

class UBoxComponent;

USTRUCT()
struct FCatStairFlight
{
	GENERATED_BODY()
	FString Name;
	int32 Treads = 0;
	float RiseCm = 0.f;
	float RunCm = 0.f;
	float SlopeDeg = 0.f;
	/** A floor point a little before the first step and one past the top, and the way up (horizontal). */
	FVector Bottom = FVector::ZeroVector;
	FVector Top = FVector::ZeroVector;
	FVector UpDir = FVector::ForwardVector;
	FVector RampCenter = FVector::ZeroVector;
	FQuat RampQuat = FQuat::Identity;
	FVector RampExtent = FVector::ZeroVector;
};

UCLASS()
class CATSIMULATOR_API UCatStairRampSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	static UCatStairRampSubsystem* Get(const UObject* WorldContext);

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatStairRampSubsystem, STATGROUP_Tickables); }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

	const TArray<FCatStairFlight>& GetFlights() const { return Flights; }
	/** The ramp boxes (one per flight, same order). */
	const TArray<TObjectPtr<UBoxComponent>>& GetRamps() const { return Ramps; }

private:
	void Load();
	void ApplyEnabled(bool bOn);

	UPROPERTY() TObjectPtr<AActor> Holder;
	UPROPERTY() TArray<TObjectPtr<UBoxComponent>> Ramps;
	TArray<FCatStairFlight> Flights;
	int32 Applied = -1;
};
