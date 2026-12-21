// Live 3D character selection: three sitting cats on the sunlit living-room rug, hover/keyboard focus makes the
// focused cat dance (0.18 s blend) to a groove, confirm blends the camera into the chosen cat (0.85 s cubic).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameFramework/Actor.h"
#include "CatTypes.h"
#include "CatSelectionSubsystem.generated.h"

class ACatCharacter;
class ACineCameraActor;
class APlayerController;
class UCatMusicSynthComponent;

/** Placed by the world builder near the family-room rug; finds a clear strip of floor for the lineup. */
UCLASS()
class CATSIMULATOR_API ACatSelectionStage : public AActor
{
	GENERATED_BODY()
public:
	ACatSelectionStage();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Selection") TObjectPtr<UCatMusicSynthComponent> Music;
	UPROPERTY(EditAnywhere, Category = "Selection") float Spacing = 62.f;
	/** Minimum camera distance; the actual distance is computed so the whole lineup (+ dance room) fits the frame. */
	UPROPERTY(EditAnywhere, Category = "Selection") float CameraDistance = 165.f;
	UPROPERTY(EditAnywhere, Category = "Selection") float CameraHeight = 30.f;
	UPROPERTY(EditAnywhere, Category = "Selection") float FocalLength = 32.f;
	UPROPERTY(EditAnywhere, Category = "Selection") float SensorWidth = 36.f;
	/** Free floor radius around each cat (the focused cat dances). */
	UPROPERTY(EditAnywhere, Category = "Selection") float DanceRadius = 34.f;
	// 0 = the authored spot (the family room by the slider, TV wall behind the cats). A search wandered out under the
	// pergola: its roof passes the ceiling test, and the room's furniture rejects most nearby spots.
	UPROPERTY(EditAnywhere, Category = "Selection") float SearchRadius = 0.f;
	// interior start scene: lineup and camera both under a ceiling (the search must not wander out onto the deck)
	UPROPERTY(EditAnywhere, Category = "Selection") bool bRequireIndoors = true;
	// score cost per 45-degree step away from the authored facing (keeps the TV wall / slider composition)
	UPROPERTY(EditAnywhere, Category = "Selection") float YawPenalty = 260.f;

	/**
	 * Search for the best lineup near this actor: three slots on one flat floor level (no steps or hearths) with
	 * room to dance, a camera that frames all three with margin at any window aspect (horizontal FOV is kept),
	 * no occluder in front of the lens, and the deepest background. Fills slots (screen left -> right) and camera.
	 */
	bool ResolveLineup(TArray<FTransform>& OutSlots, FTransform& OutCamera);
	float GetResolvedCameraDistance() const { return ResolvedDistance; }

private:
	float ResolvedDistance = 165.f;
};

UCLASS()
class CATSIMULATOR_API UCatSelectionSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()
public:
	static UCatSelectionSubsystem* Get(const UObject* WorldContext);

	/** Stage the cats and take the player's view (startup and "Switch Cat"). */
	void BeginSelection(APlayerController* PC, bool bBlendCamera);
	void EndSelection();
	/** Starts the selection music once the screen is really visible (the loading overlay has gone). */
	void UpdateMusic();
	bool IsActive() const { return bActive; }

	void SetFocus(int32 Index);
	void FocusNext();
	void FocusPrev();
	void UpdateHover(APlayerController* PC);
	/** Confirm the focused cat (or Index if >= 0). */
	void Confirm(APlayerController* PC, int32 Index = -1);

	int32 GetFocusIndex() const { return Focus; }
	ACatCharacter* GetCat(int32 Index) const;
	int32 NumCats() const { return Cats.Num(); }
	ACineCameraActor* GetCamera() const { return Camera.Get(); }
	ECatId GetLastChosen() const { return LastChosen; }
	double GetBeginTime() const { return BeginTime; }

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

private:
	void GatherCats();

	TArray<TWeakObjectPtr<ACatCharacter>> Cats; // left -> right: Cheezit, Oreo, Tokoyami
	TWeakObjectPtr<ACineCameraActor> Camera;
	TWeakObjectPtr<ACatSelectionStage> Stage;
	int32 Focus = 1;
	bool bActive = false;
	bool bMusicPending = false;
	FVector2D LastMouse = FVector2D(-1, -1);
	ECatId LastChosen = ECatId::None;
	double BeginTime = 0.0;
};
