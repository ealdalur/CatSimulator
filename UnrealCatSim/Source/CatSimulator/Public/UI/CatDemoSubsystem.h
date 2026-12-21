// Attract ("demo") mode: after the loading screen and before cat selection the game plays itself. It cuts between
// the Blender camera views (7-10 s each, slow dolly / truck / orbit / crane / pan moves, fades through black), the
// three cats roam on their AI and are placed in each shot while it is black, a calm generative piano piece plays and
// "Press any key to begin..." pulses at the bottom. Any key / mouse button / gamepad button goes to the selection
// screen. Rendered with gameplay Lumen and the gameplay auto exposure (the camera carries no post-process overrides).
// Verification runs (-CatVerify) and -NoCatDemo go straight to the selection screen.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameFramework/Actor.h"
#include "CatDemoSubsystem.generated.h"

class APlayerController;
class UCameraComponent;
class UCatMusicSynthComponent;
class SWidget;
class FCatDemoInput;

/** Camera + 2D stereo music for the attract mode. */
UCLASS(NotPlaceable, Transient)
class CATSIMULATOR_API ACatDemoRig : public AActor
{
	GENERATED_BODY()
public:
	ACatDemoRig();
	UPROPERTY(VisibleAnywhere, Category = "Demo") TObjectPtr<UCameraComponent> Camera;
	UPROPERTY(VisibleAnywhere, Category = "Demo") TObjectPtr<UCatMusicSynthComponent> Music;
};

UCLASS()
class CATSIMULATOR_API UCatDemoSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	static UCatDemoSubsystem* Get(const UObject* WorldContext);
	/** Off for verification runs and -NoCatDemo. */
	static bool IsEnabled();
	static bool IsDemoActive(const UObject* WorldContext);

	/** Takes the player's view and starts the attract mode (it holds on the first shot while the loading screen is
	 *  up). Returns false if it cannot run (no cameras / cats); the caller then starts the selection screen. */
	bool Begin(APlayerController* PC);
	bool IsActive() const { return Phase != EPhase::Off; }
	/** Any key: fade out and hand over to the selection screen. */
	void RequestExit();
	/** Props, doors, the Roborock and easter eggs back to their placed state (runs during the hand-over). */
	void ResetHouse();

	// overlay bindings
	FText GetCaption() const { return Caption; }
	float GetOverlayOpacity() const;
	float GetCaptionOpacity() const;
	float GetPromptOpacity() const;

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UCatDemoSubsystem, STATGROUP_Tickables); }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }
	virtual void Deinitialize() override;

private:
	enum class EPhase : uint8 { Off, Loading, Running, Exiting };
	enum class EMove : uint8 { Dolly, Truck, Crane, Orbit, Pan };

	void StartShot(bool bFirst);
	void BuildMotion(int32 ShotIndex);
	FTransform EvalCamera(float U) const;
	void PlaceCats();
	void SetCatsHeld(bool bHeld);
	void StartRunning();
	void Finish();
	void ShowOverlay();
	void RemoveOverlay();
	int32 NextShotIndex();
	float FadeAlpha() const;

	EPhase Phase = EPhase::Off;
	TWeakObjectPtr<APlayerController> Player;
	TWeakObjectPtr<ACatDemoRig> Rig;
	TSharedPtr<SWidget> Overlay;
	TSharedPtr<FCatDemoInput> Input;

	// shot playback
	TArray<int32> Deck;
	int32 Shot = -1;
	float ShotTime = 0.f;
	float ShotDuration = 8.f;
	bool bFirstShot = true;
	float RunTime = 0.f;  // since the loading screen went away
	float ExitTime = 0.f;
	float ExitFrom = 0.f; // fade alpha when the exit began
	FText Caption;

	// motion of the current shot (U = 0..1 over the shot)
	EMove Move = EMove::Pan;
	FVector BasePos = FVector::ZeroVector;
	FRotator BaseRot = FRotator::ZeroRotator;
	FVector MoveAxis = FVector::ZeroVector; // translation moves: full travel (centred on the Blender camera)
	FVector Pivot = FVector::ZeroVector;    // orbit
	float SweepDeg = 0.f;                   // orbit / pan: full sweep
	float Fov = 80.f;
};
