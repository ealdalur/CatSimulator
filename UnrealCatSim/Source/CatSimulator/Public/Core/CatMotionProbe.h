// Diagnostic (-CatMotionProbe -NoCatDemo; -CatMotionQuit exits when done; -CatMotionKinds=stairs_up,cam_orbit runs only those
// kinds; -CatMotionFlights=N tries every Nth stair flight; -CatMotionFixesOnly skips the cat.MotionFixes 0 pass): after the loading screen, walks the player cat up and down the
// stair flights of stairs_manifest.json, stands it on them, and orbits the camera around it beside walls and on stairs -
// each case once with cat.MotionFixes 0 (the old behaviour) and once with 1. It reports whether the cat got up / down,
// how long it was stuck or in the air, how much the body tilt jittered, how hard the camera jolted vertically, and how
// close the camera came to (or how far into) the cat's body. Report: Saved/MotionProbe/report.json and
// "Motion probe:" log lines.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CatMotionProbe.generated.h"

class ACatCharacter;

UCLASS()
class CATSIMULATOR_API UCatMotionProbe : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatMotionProbe, STATGROUP_Tickables); }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

private:
	struct FCase
	{
		FString Kind;
		FString Name;
		float Duration = 4.f;
		FVector Feet = FVector::ZeroVector;
		float Yaw = 0.f;
		/** Walk cases: the way to go, and where the cat should end up. */
		FVector Dir = FVector::ZeroVector;
		FVector Goal = FVector::ZeroVector;
		bool bGoal = false;
		bool bOrbit = false;
		/** Fast, mouse-like orbit: a turn every 3 s, pitch -60..+40 (looking up from low as well). */
		bool bFast = false;
	};
	struct FResult
	{
		FString Kind;
		FString Name;
		int32 Mode = 0;
		bool bSkipped = false;
		bool bReached = false;
		float TimeToGoal = -1.f;
		float StuckS = 0.f;          // input held, horizontal speed under 30 cm/s
		float AirS = 0.f;            // in the falling mode
		float PitchJitter = 0.f;     // RMS of the tilt's second difference per frame (deg)
		int32 PitchReversals = 0;    // the tilt changing direction by more than 0.75 deg
		float PitchSpan = 0.f;       // max - min tilt in the last 1.5 s (standing cases)
		float CamJerkRms = 0.f;      // camera height: RMS of the second difference per frame (cm)
		float CamJerkMax = 0.f;
		float CamStepMax = 0.f;      // largest one-frame height change of the camera off its 5-frame trend (cm)
		float MinClearance = 1000.f; // camera to the cat's body surface (cm, negative inside)
		int32 FramesInside = 0;      // clearance under 0
		int32 FramesHidden = 0;
		float MaxCamMove = 0.f;      // largest one-frame camera move (cm): pops
		FString MaxMoveAt;           // when, and the boom's state then
		float PumpMax = 0.f;         // unobstructed frames: |boom length - the plain engine boom's| (cm)
		float PumpSum = 0.f;
		int32 NOpen = 0;
		float PitchStealMax = 0.f;   // |camera pitch - the player's control pitch| (deg)
		FString PumpAt, StealAt;
		float LastCtrlPitch = 0.f;
		int32 Frames = 0;
		FString EndState;
	};

	void BuildCases();
	void BeginMode(int32 NewMode);
	void StartCase();
	void MeasureFrame(float Dt);
	void EndCase();
	void WriteReport();
	void PlaceCat(ACatCharacter* C, const FVector& Feet, float Yaw, float Pitch = -15.f);
	bool FloorAt(const FVector& At, FVector& OutFeet) const;
	ACatCharacter* PlayerCat() const;

	int32 Stage = 0;
	float Time = 0.f;
	int32 Mode = 0;
	int32 Index = 0;
	float CaseTime = 0.f;
	bool bLive = false;
	FResult Cur;
	TArray<FCase> Cases;
	TArray<FResult> Results;
	// per-case histories
	TArray<float> Pitch;
	TArray<float> CamZ;
	FVector LastCam = FVector::ZeroVector;
	bool bHasLastCam = false;
};
