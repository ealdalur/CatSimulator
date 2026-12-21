// Autonomous housemate brain: personality-weighted activities (lounging, perching, zoomies, prop swatting,
// socialising), reactions (dance parties, fights, tag) and ballistic nav-link traversal.
#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "CatTypes.h"
#include "CatAIController.generated.h"

class ACatCharacter;
class UNavLinkCustomComponent;
class ASwattableProp;

UENUM(BlueprintType)
enum class ECatAIState : uint8
{
	Idle,
	Rest,
	Wander,
	GoPerch,
	Perched,
	Socialize,
	SwatProp,
	Stretch,
	Dance,
	Watch,
	Fight,
	Flee,
	TagChase,
	TagRun,
	Follow
};

UCLASS()
class CATSIMULATOR_API ACatAIController : public AAIController
{
	GENERATED_BODY()
public:
	ACatAIController();

	/** Called by ACatNavJumpLinkBuilder when the path reaches a jump link. */
	bool BeginLinkJump(UNavLinkCustomComponent* Link, const FVector& DestPoint);

	ECatAIState GetCatState() const { return State; }
	FString GetStateName() const;
	/** Verification / scripting: force a perch trip. */
	bool GoToPerch(FName PerchId);

	/** Verification: freeze autonomous activities (fights and dance-joins still react). */
	bool bHoldForScript = false;

	/** Attract / demo mode: keep activities within Radius of Center so the cat stays in the current shot
	 *  (wander, rest, stretch, nearby perches and cats only). Radius 0 = free roaming. */
	void SetLeash(const FVector& Center, float Radius);
	/** The cat was just moved (demo shot change): drop the current activity and pick a new one shortly. */
	void OnTeleported();

	int32 NumLinkJumps = 0;
	int32 NumPerchesReached = 0;
	int32 NumActivities = 0;

	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;
	virtual void OnMoveCompleted(FAIRequestID RequestID, const FPathFollowingResult& Result) override;

private:
	ACatCharacter* Cat() const;
	void SetState(ECatAIState S, float Duration = 0.f);
	void ChooseActivity();
	bool StartWander(float Radius);
	bool IsLeashed() const { return LeashRadius > 0.f; }
	bool InLeash(const FVector& P, float Slack = 1.f) const { return !IsLeashed() || FVector::Dist2D(P, LeashCenter) <= LeashRadius * Slack; }
	bool StartPerchTrip();
	bool StartSocial();
	bool StartSwatProp();
	bool StartFollow();
	void TickFight(float Dt);
	void TickTag(float Dt);
	void TickFlee(float Dt);
	bool MoveAwayFrom(const FVector& Threat, float Distance);
	void OnArrived(bool bSuccess);

	UFUNCTION() void HandleLanded(bool bOnPerch);
	void HandleDance(ACatCharacter* Source, ECatClip Clip, bool bStarted);
	void HandleFight(ACatCharacter* A, ACatCharacter* B, bool bStarted);
	void HandleNoise(ACatCharacter* Source, const FVector& Location, float Loudness);

	ECatAIState State = ECatAIState::Idle;
	float StateTime = 0.f;
	float StateDuration = 0.f;
	FName GoalPerch;
	TWeakObjectPtr<ACatCharacter> GoalCat;
	TWeakObjectPtr<ASwattableProp> GoalProp;
	TWeakObjectPtr<ACatCharacter> DanceLeader;
	ECatClip PendingDance = ECatClip::MAX;
	FVector WatchTarget = FVector::ZeroVector;
	TWeakObjectPtr<UNavLinkCustomComponent> ActiveLink;
	float LinkTime = 0.f;
	float ActionTimer = 0.f;
	float CircleAngle = 0.f;
	float RepathTimer = 0.f;
	FDelegateHandle DanceHandle, FightHandle, NoiseHandle;
	FVector LeashCenter = FVector::ZeroVector;
	float LeashRadius = 0.f;
};
