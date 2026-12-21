// Rideable robot vacuum: swipe it to start/stop a cleaning run; cats can hop on top and ride.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CatTypes.h"
#include "RoborockVacuum.generated.h"

class UStaticMeshComponent;
class UCatImpactSynthComponent;

UENUM(BlueprintType)
enum class ERoborockState : uint8
{
	Docked,
	Cleaning,
	Returning
};

UCLASS()
class CATSIMULATOR_API ARoborockVacuum : public AActor, public ICatInteractable
{
	GENERATED_BODY()
public:
	ARoborockVacuum();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Roborock") TObjectPtr<UStaticMeshComponent> Body;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Roborock") TObjectPtr<UStaticMeshComponent> Lidar;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Roborock") TObjectPtr<UStaticMeshComponent> Bumper;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Roborock") TObjectPtr<UCatImpactSynthComponent> Motor;

	UPROPERTY(EditAnywhere, Category = "Roborock") float Speed = 32.f;
	UPROPERTY(EditAnywhere, Category = "Roborock") float TurnRate = 150.f;
	UPROPERTY(EditAnywhere, Category = "Roborock") float MaxRoam = 950.f;
	UPROPERTY(EditAnywhere, Category = "Roborock") float RunLength = 150.f;

	UFUNCTION(BlueprintCallable, Category = "Roborock") void StartCleaning();
	UFUNCTION(BlueprintCallable, Category = "Roborock") void ReturnToDock();
	/** Back on the dock, switched off, no rider (house reset). */
	void ResetToDock();
	ERoborockState GetState() const { return State; }
	ACatCharacter* GetRider() const { return Rider.Get(); }

	virtual int32 GetSwipePriority() const override { return 2; }
	virtual bool HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection) override;

	virtual void Tick(float DeltaSeconds) override;

	float DistanceTravelled = 0.f;
	int32 NumRides = 0;

protected:
	virtual void BeginPlay() override;

private:
	void Drive(float Dt, float DesiredYaw, bool bHasDesired);
	void DetectRider();

	ERoborockState State = ERoborockState::Docked;
	FVector DockLocation = FVector::ZeroVector;
	FRotator DockRotation = FRotator::ZeroRotator;
	float TurnRemaining = 0.f;
	float RunTime = 0.f;
	float WanderPhase = 0.f;
	float RiderCheck = 0.f;
	TWeakObjectPtr<ACatCharacter> Rider;
};
