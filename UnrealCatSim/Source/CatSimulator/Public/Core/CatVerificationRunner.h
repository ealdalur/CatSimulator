// In-map verification (spec Phase 6). Spawned by ACatGameMode when the game runs with -CatVerify.
// Drives the real gameplay systems through gates 1-4, saves path-traced / Lumen captures of the
// reference cameras to Saved/VerificationRenders/, compares them against the Cycles references and
// writes verification_report.json. -CatVerifyQuit exits when done.
#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"
#include "GameFramework/Actor.h"
#include "CatVerificationRunner.generated.h"

class ACatCharacter;
class ACameraActor;
class ASwattableProp;
class AInteractableDoor;
class FJsonObject;

UCLASS()
class CATSIMULATOR_API ACatVerificationRunner : public AActor
{
	GENERATED_BODY()
public:
	ACatVerificationRunner();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** Path-tracer samples per pixel used for reference captures (-CatCaptureSPP=). */
	int32 CaptureSPP = 128;

private:
	struct FStep
	{
		FString Name;
		TFunction<void()> Begin;
		TFunction<bool(float)> Update; // returns true when finished; arg = seconds since Begin
		float Timeout = 30.f;
	};

	void BuildSteps();
	void AddStep(const FString& Name, float Timeout, TFunction<void()> Begin, TFunction<bool(float)> Update);
	void Record(int32 Gate, const FString& Check, bool bPass, const FString& Detail, TSharedPtr<FJsonObject> Extra = nullptr);
	void Finish();

	// Helpers
	APlayerController* PC() const;
	int32 PathTracerSamples(int32* OutTarget = nullptr) const;
	FString DescribeSpot(const FVector& From, float Depth, const AActor* IgnoreExtra = nullptr) const;
	ACatCharacter* PlayerCat() const;
	TArray<ACatCharacter*> AllCats() const;
	ACatCharacter* CatById(uint8 Id) const;
	void Teleport(ACatCharacter* Cat, const FVector& Feet, float Yaw) const;
	FVector Feet(const ACatCharacter* Cat) const;
	bool TraceFloor(const FVector& From, float Depth, FVector& OutHit, FVector& OutNormal, const AActor* IgnoreExtra = nullptr) const;
	bool CapsuleFree(const FVector& Center, float Radius, float HalfHeight) const;
	void ResetCat(ACatCharacter* Cat) const;
	void ShowHUD(bool bShow) const;
	ACameraActor* ViewFromCamera(const FString& Prefix);
	ACameraActor* ViewFromShot(const struct FCatCameraShot& Shot);

	/**
	 * Graphics audit (-CatGfxAudit): only renders. Every shot of GraphicsAudit/scenes.json (the authored
	 * Blender cameras + three-cat showcases, written by tools/graphics_audit/render_cycles_reference.py)
	 * is captured in Mode 2 (Lumen HWRT) and Mode 1 (path tracer) into GraphicsAudit/Game/Mode*_.../.
	 * Filters: -CatGfxShots=Cam_01,Cats_  -CatGfxModes=1|2|12
	 */
	void BuildGraphicsAuditSteps();
	void StageAuditCats(const TArray<TSharedPtr<class FJsonValue>>& Cats);
	TArray<TSharedPtr<FJsonObject>> AuditCaptures;
	/**
	 * Asynchronous viewport capture through FScreenshotRequest (pixels are read inside the viewport draw,
	 * before Present; reading the back buffer from Tick returns black on DX12 flip-model swap chains).
	 * Call every tick: returns 0 while pending, 1 when OutPixels holds the saved frame, -1 on failure.
	 */
	int32 PollCapture(const FString& FileName, TArray<FColor>& OutPixels, FIntPoint& OutSize, bool bShowUI = false);
	void HandleScreenshot(int32 Width, int32 Height, const TArray<FColor>& Colors);
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	void CompareWithReference(const FString& CamName, const FString& Label, const TArray<FColor>& Px, const FIntPoint& Size, bool bInterior);
	float SunLux() const;

	// Perch gate state
	struct FPerchTry
	{
		FName Id;
		FVector Top;
		float Radius;
		TArray<FVector> Starts;
		int32 StartIdx = 0;
	};
	TArray<FPerchTry> PerchTries;
	int32 PerchIdx = 0;
	int32 PerchPhase = 0;
	double PhaseStart = 0.0;
	int32 PerchPass = 0;
	TArray<FString> PerchLog;
	bool bJumpLaunched = false;
	bool bSawAirborne = false;

	// Crouch gate
	struct FUnderTry { FName Id; FVector Outside; FVector Under; };
	TArray<FUnderTry> UnderTries;
	int32 UnderIdx = 0;
	int32 UnderPhase = 0;
	int32 UnderPass = 0;
	int32 UnderBedPass = 0;
	int32 UnderTablePass = 0;

	// Door gate
	TArray<FName> DoorIds;
	int32 DoorIdx = 0;
	int32 DoorPhase = 0;
	TWeakObjectPtr<AInteractableDoor> CurDoor;
	FTransform DoorClosedXf;
	FVector DoorCatSide = FVector::ZeroVector;
	int32 DoorPass = 0;

	// Prop gate
	struct FPropTrack
	{
		TWeakObjectPtr<ASwattableProp> Prop;
		FVector Start;
		FVector Last;
		float PeakSpeed = 0.f;
		bool bTunnel = false;
		FString TunnelInfo;
	};
	TArray<FPropTrack> Props;
	bool bEggSwiped = false;
	bool bEggFallback = false;

	// Fight gate
	TSet<uint8> FightStates;
	int32 FightSwipes = 0;
	double LastFightSwipe = 0.0;

	// Frame pacing
	TArray<float> FrameTimes;
	bool bMeasuring = false;
	double MeasureStart = 0.0;
	int32 CameraRefreshes = 0;
	TSharedPtr<class ISceneViewExtension, ESPMode::ThreadSafe> PTProbe;
	int32 LastCaptureLogTick = -1;
	TArray<TWeakObjectPtr<class AInteractableDoor>> NeighbourDoors;
	FDelegateHandle ShotHandle;
	bool bShotRequested = false;
	bool bShotReceived = false;
	double ShotRequestTime = 0.0;
	TArray<FColor> ShotPixels;
	FIntPoint ShotSize = FIntPoint::ZeroValue;

	TArray<FStep> Steps;
	int32 StepIndex = -1;
	double StepStart = 0.0;
	TArray<TSharedPtr<FJsonObject>> Results;
	TSharedPtr<FJsonObject> Metrics;
	UPROPERTY(Transient) TObjectPtr<ACameraActor> ShotCamera;
	FString OutDir;
	bool bDone = false;
};
