// GTA-style cat brawls: standoff -> brawl (swipes, pounces, dodges) -> tornado tussle -> knockdown / flee.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CatCombatComponent.generated.h"

class ACatCharacter;

UENUM(BlueprintType)
enum class ECatFightState : uint8
{
	Calm,
	Standoff,
	Brawl,
	Tussle,
	Knockdown,
	Flee
};

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatCombatComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UCatCombatComponent();

	UPROPERTY(EditAnywhere, Category = "Fight") float MaxComposure = 100.f;
	UPROPERTY(EditAnywhere, Category = "Fight") float SwipeDamage = 14.f;
	UPROPERTY(EditAnywhere, Category = "Fight") float StandoffDuration = 1.0f;
	UPROPERTY(EditAnywhere, Category = "Fight") float TussleDuration = 0.9f;
	UPROPERTY(EditAnywhere, Category = "Fight") float RegenPerSecond = 4.f;
	UPROPERTY(EditAnywhere, Category = "Fight") float CalmDownAfter = 7.f;

	bool IsInFight() const { return State != ECatFightState::Calm; }
	ECatFightState GetState() const { return State; }
	ACatCharacter* GetOpponent() const { return Opponent.Get(); }
	float GetComposure() const { return Composure; }
	float GetComposureFraction() const { return Composure / FMath::Max(1.f, MaxComposure); }
	float GetSpeedScale() const;
	bool IsInvulnerable() const { return InvulnerableLeft > 0.f; }
	float GetStateTime() const { return StateTime; }

	/** Another cat's paw connected with us. */
	void ReceiveSwipe(ACatCharacter* From, const FVector& Direction);
	/** Enter a standoff with Other (both sides). */
	void BeginStandoff(ACatCharacter* Other);
	/** Space during a fight: dodge hop (with lateral input) or pounce (toward opponent). */
	bool HandleJumpInput(const FVector& InputAcceleration);
	bool TryPounce();
	bool TryDodge(const FVector& Direction);
	/** Called by the opponent when its pounce lands on us. */
	void StartTussle(ACatCharacter* Pouncer, bool bLeader);
	void EndFight(bool bNotify = true);
	/** Give up (composure gone). */
	void Flee();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	// stats for verification
	int32 NumHitsLanded = 0;
	int32 NumHitsTaken = 0;
	int32 NumTussles = 0;

private:
	ACatCharacter* Cat() const;
	void SetState(ECatFightState S);
	void ApplyDamage(float Amount, ACatCharacter* From, const FVector& Dir);
	void UpdateTussle(float Dt);
	void SpawnTufts(const FVector& Where, const FVector& Dir, int32 Count) const;
	void ScatterProps(const FVector& Center, float Radius, float Strength) const;

	ECatFightState State = ECatFightState::Calm;
	TWeakObjectPtr<ACatCharacter> Opponent;
	float Composure = 100.f;
	float StateTime = 0.f;
	float SinceLastHit = 0.f;
	float InvulnerableLeft = 0.f;
	bool bPounceArmed = false;
	float PounceArmedLeft = 0.f;
	bool bTussleLeader = false;
	FVector TussleCenter = FVector::ZeroVector;
	float TussleAngle = 0.f;
	float TussleTuftTimer = 0.f;
};
