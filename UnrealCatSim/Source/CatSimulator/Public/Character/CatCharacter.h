// The playable / AI cat pawn: Cheezit, Oreo or Tokoyami.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "CatTypes.h"
#include "CatCharacter.generated.h"

class USpringArmComponent;
class UCameraComponent;
class UCatProfileDataAsset;
class UCatAnimInstance;
class UCatJumpComponent;
class UCatPawSwipeComponent;
class UCatCombatComponent;
class UCatSocialComponent;
class UCatSynthComponent;
class UCatBodyClearanceComponent;
class UGroomComponent;
class USphereComponent;

UCLASS()
class CATSIMULATOR_API ACatCharacter : public ACharacter, public ICatInteractable
{
	GENERATED_BODY()

public:
	ACatCharacter(const FObjectInitializer& ObjectInitializer);

	// ---- identity -------------------------------------------------------------------------
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat")
	ECatId CatId = ECatId::Cheezit;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCatProfileDataAsset> Profile;

	/** Lineup transform on the character-selection stage (set by the stage). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat")
	FTransform SelectionTransform;

	// ---- components -----------------------------------------------------------------------
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<USpringArmComponent> CameraArm;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCameraComponent> FollowCamera;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCatJumpComponent> JumpComp;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCatPawSwipeComponent> SwipeComp;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCatCombatComponent> CombatComp;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCatSocialComponent> SocialComp;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCatSynthComponent> Voice;

	/** Keeps head, rump and ears out of walls, glass, ceilings and other cats (the capsule only covers the middle). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UCatBodyClearanceComponent> BodyClearance;

	/** Strand fur bound to the mesh (the profile's Fur / FurBinding); empty when the profile has none. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<UGroomComponent> FurComp;

	/** Query-only CatBody spheres over the head and the haunches, placed by BodyClearance, for other cats to bump. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<USphereComponent> HeadBody;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	TObjectPtr<USphereComponent> RumpBody;

	// ---- tuning ---------------------------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Cat|Movement") float TrotSpeed = 280.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Movement") float SprintSpeed = 560.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Movement") float WalkSpeed = 120.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Movement") float StalkSpeed = 75.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float ArmIndoor = 145.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float ArmOutdoor = 210.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float ArmFightExtra = 45.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float BaseFOV = 68.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float SprintFOVBoost = 6.f;

	/** Ballistic gravity used by the perch solver (UU/s^2). */
	static constexpr float CatGravity = 1600.f;
	static constexpr float StandRadius = 10.f;
	// Belly crawl: 11 cm tall (+~2 cm floor float) and 11 cm wide, enough for the 13.4 cm gap under the master bed.
	static constexpr float CrouchRadius = 5.5f;
	/** Camera-arm collision probe radius standing / crouched (the crouched pivot is low: a 9 cm probe hits the floor). */
	static constexpr float StandProbeSize = 9.f;
	static constexpr float CrouchProbeSize = 4.f;

	// ---- API ------------------------------------------------------------------------------
	UFUNCTION(BlueprintCallable, Category = "Cat") void InitializeFromProfile();
	UFUNCTION(BlueprintCallable, Category = "Cat") UCatAnimInstance* GetCatAnim() const;

	void SetSprinting(bool bSprint);
	bool IsSprinting() const { return bSprinting; }
	void SetWalking(bool bWalk);
	void ToggleCrouch();
	void SetCrouchHeld(bool bHeld);
	/** Space pressed / released: charge the jump while held, leap on release (fights: dodge / pounce on press). */
	bool PressJump();
	bool ReleaseJump();
	bool RequestSwipe();
	bool RequestSocial();
	void CycleDance();
	void StartDance(ECatClip DanceClip, float Duration = 0.f);
	void StopDance();
	bool IsDancing() const { return Posture == ECatPosture::Dance; }
	ECatClip GetDanceClip() const { return DanceClip; }

	void SetPosture(ECatPosture NewPosture, ECatClip Clip = ECatClip::MAX, float Blend = 0.25f);
	ECatPosture GetPosture() const { return Posture; }
	/** Returns to free locomotion (stands up from sit/loaf/cuddle/dance). */
	void ReturnToLocomotion(float Blend = 0.2f);

	/** One-shot full body clip; returns duration. */
	float PlayAction(ECatClip Clip, float Rate = 1.f, float BlendIn = 0.08f, float BlendOut = 0.15f);
	float PlayUpperBody(ECatClip Clip, float Rate = 1.f);

	void PlayVoice(ECatVoice V, float Intensity = 1.f);
	void SetPurring(float Intensity);

	/** Selection screen: sitting vs. signature dance when focused. */
	void SetSelectionFocused(bool bFocused);
	void StageForSelection();
	void LeaveSelectionStage();
	bool IsSelectionStaged() const { return bSelectionStaged; }

	/** Locks movement input (cuddles, mantles, knockdowns). */
	void SetMovementLocked(bool bLocked) { bMovementLocked = bLocked; }
	bool IsMovementLocked() const { return bMovementLocked; }
	bool IsPlayerCat() const;

	/**
	 * Graphics audit: hold a still clip pose (frozen at Time) at the current transform with no movement,
	 * idle behaviour, look-at or foot IK, so the frame matches the Cycles reference of the same pose.
	 */
	void BeginAuditPose(ECatClip Clip, float Time);
	void EndAuditPose();
	bool IsAuditPosed() const { return bAuditPose; }

	void SetLookAtTarget(const FVector& Target) { LookAtTarget = Target; bHasLookAt = true; }
	void ClearLookAt() { bHasLookAt = false; }

	/** Face a world location instantly (yaw only). */
	void FaceLocation(const FVector& Location);

	ECatSurface GetSurfaceUnderPaws() const;
	bool IsIndoors() const { return bIndoors; }
	const FLinearColor& GetCoatColorA() const;
	const FLinearColor& GetCoatColorB() const;

	// ICatInteractable
	virtual int32 GetSwipePriority() const override { return 3; }
	virtual bool HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection) override;

	// ACharacter
	virtual void Tick(float DeltaSeconds) override;
	virtual void Landed(const FHitResult& Hit) override;
	virtual void OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;
	virtual void OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void OnConstruction(const FTransform& Transform) override;

	/** Yaw (deg) applied to the skeletal mesh so the cat faces +X; determined from Head-Pelvis. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Cat")
	float MeshYawOffset = 0.f;

	/** Verification: (Head - Pelvis) . ActorForward after orientation fix. */
	UFUNCTION(BlueprintCallable, Category = "Cat")
	float MeasureForwardAlignment() const;

	/** Wears the profile's strand fur in the path tracer only, and keeps the mesh in Lumen's GI scene unless cat.gfx.CatsInLumenGI is 0; the graphics subsystem calls this on every mode switch. */
	void RefreshFur();

	/** Shell fur on screen (the profile's mesh has shell layers) that the subsystem's Lumen fur filter should soften. */
	bool WantsFurFilter() const;

	/** Distance (cm) from P to the surface of the cat's body - capsule, head and haunches as swept spheres, ears and a
	 *  little fur - negative inside it. The camera keeps out of it. */
	float CameraClearanceAt(const FVector& P) const;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	void ApplyMovementSpeeds();
	void UpdateCamera(float Dt);
	void UpdateFootsteps(float Dt);
	void UpdateAnimInputs(float Dt);
	void FixMeshOrientation();
	void BeginCrouchShrink();

	ECatPosture Posture = ECatPosture::Locomotion;
	ECatClip DanceClip = ECatClip::MAX;
	int32 DanceCycleIndex = -1;
	float DanceTimeLeft = 0.f;
	bool bSprinting = false;
	bool bWalking = false;
	bool bMovementLocked = false;
	bool bAuditPose = false;
	bool bCrouchHeld = false;
	bool bIndoors = true;
	float IndoorCheckTimer = 0.f;
	float StrideAccum = 0.f;
	float LastYaw = 0.f;
	float FallStartZ = 0.f;
	bool bWasFalling = false;
	FVector LookAtTarget = FVector::ZeroVector;
	bool bHasLookAt = false;
	bool bProfileApplied = false;
	float IdleTimer = 0.f;
	float CurrentArm = 145.f;
	float CameraPivotZ = 0.f; // camera arm height over the capsule centre (keeps the view up while crouched)
	bool bSelectionStaged = false;
};
