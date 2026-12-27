// Diagnostic (-CatCollisionProbe, run with -NoCatDemo; -CatProbeQuit exits when done, -CatProbeKinds=glass_jump,wall_walk
// runs only those kinds): after the loading screen,
// drives the player cat into window and door glass (on foot and jumping), into walls (head-on and turning), straight up
// into ceilings, stands it up beside panes, closes every door on it and walks it into another cat - each case once with
// cat.CollisionFixes 0 (the old behaviour) and once with 1 - and reports how far body points (nose, head, ears, chest,
// haunches) get past the first surface, whether the capsule crossed to the far side, how far a closing door shoved the
// cat and how deep two cats' bodies overlap. Report: Saved/CollisionProbe/report.json and "Collision probe:" log lines.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CatCollisionProbe.generated.h"

class ACatCharacter;
class AInteractableDoor;
class ASwattableProp;

UCLASS()
class CATSIMULATOR_API UCatCollisionProbe : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatCollisionProbe, STATGROUP_Tickables); }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

private:
	struct FCase
	{
		FString Kind;
		FString Name;
		float Duration = 1.6f;
		/** Places the cats; false skips the case. */
		TFunction<bool()> Setup;
		/** Every frame, with the seconds since Setup. */
		TFunction<void(float)> Drive;
		/** The surface the cat must stay in front of: a point on it and its normal towards the cat's side. */
		bool bPlane = false;
		FVector PlanePoint = FVector::ZeroVector;
		FVector PlaneNormal = FVector::ZeroVector;
		bool bOtherCat = false;
		/** Glass cases: the pane's bounds; crossing its plane only counts within them (angled bay panes). */
		FBox PaneBox = FBox(ForceInit);
		/** Door cases: measure from when Drive has put the cat in the doorway. */
		bool bDeferMeasure = false;
		TWeakObjectPtr<AInteractableDoor> Door;
	};
	struct FResult
	{
		FString Kind;
		FString Name;
		int32 Mode = 0;
		bool bSkipped = false;
		float MaxPen = 0.f;       // body point past the first surface seen from the capsule centre (cm)
		FString MaxPenPoint;
		FString MaxPenWhat;       // what that point was inside: actor / component, and how high above the feet
		float MaxPlanePen = 0.f;  // body point past the case's surface plane, collision or not (door glass had none)
		float MaxCross = 0.f;     // capsule centre past the plane (cm)
		float MaxCatDepth = 0.f;  // body overlap with the other cat (cm)
		float Shove = 0.f;        // door cases: how far the cat was moved from where it was put (cm)
		float DoorOpenAtEnd = 0.f;
		int32 BlockedByCat = 0;
		float EndPen = 0.f;       // the same two at the last frame: what stays visible, not a one-frame touch
		float EndPlanePen = 0.f;
		int32 Pushes = 0;         // BodyClearance activity during the case
		int32 LedgeHolds = 0;
		int32 Turns = 0;
		FString EndState;
	};

	void FindSpots();
	void BuildCases();
	void BeginMode(int32 NewMode);
	void StartCase();
	void MeasureFrame();
	void EndCase();
	void WriteReport();
	void Park();
	void PlaceCat(ACatCharacter* C, const FVector& Feet, float Yaw);

	ACatCharacter* PlayerCat() const;
	ACatCharacter* OtherCat() const;

	int32 Stage = 0;      // 0 loading, 1 selection confirmed, 2 cases, 3 done
	float Time = 0.f;
	int32 Mode = 0;       // 0: cat.CollisionFixes 0, 1: fixes on
	int32 Index = 0;
	float CaseTime = 0.f;
	bool bLive = false;
	bool bMeasuring = true;
	int32 Pushes0 = 0, Holds0 = 0, Turns0 = 0;
	FVector PlacedAt = FVector::ZeroVector;
	FResult Cur;
	TArray<FCase> Cases;
	TArray<FResult> Results;

	struct FGlassHit { FVector Floor; FVector Point; FVector Normal; float Height; FBox Pane; };
	struct FWallHit { FVector Floor; FVector Point; FVector Normal; };
	TArray<FVector> IndoorFloors;
	TArray<FGlassHit> GlassHits;
	TArray<FWallHit> WallHits;
	TArray<TPair<FVector, float>> Ceilings; // floor point, ceiling height above it
	FVector OpenSpot = FVector::ZeroVector;
	bool bHasOpenSpot = false;
	FVector ParkSpot = FVector::ZeroVector;
	TArray<TPair<TWeakObjectPtr<ASwattableProp>, FVector>> GlassProps;
};
