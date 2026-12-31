// Pure C++ animation for the 31-bone cats: cross-faded clip layers, phase-synced gait blending,
// masked upper-body paw swipes and procedural pelvis/spine/head + 4-paw two-bone IK (no AnimBP graph).
#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimInstanceProxy.h"
#include "CatTypes.h"
#include "CatAnimInstance.generated.h"

class UAnimSequence;
class UCatProfileDataAsset;
class UCatAnimInstance;

/** One sampled clip with a cross-fade weight. */
struct FCatAnimLayer
{
	UAnimSequence* Seq = nullptr;
	ECatClip Clip = ECatClip::MAX;
	float Time = 0.f;
	float Rate = 1.f;
	bool bLoop = true;
	bool bLocomotion = false;
	float Weight = 0.f;
	float Target = 1.f;
	float BlendSpeed = 5.f;
};

/** Locomotion sample (gait) evaluated inside the locomotion layer. */
struct FCatGaitSample
{
	UAnimSequence* Seq = nullptr;
	float Time = 0.f;
	float Weight = 0.f;
};

/** Snapshot copied to the worker thread every frame. */
struct FCatAnimSnapshot
{
	TArray<FCatAnimLayer, TInlineAllocator<6>> Base;
	TArray<FCatGaitSample, TInlineAllocator<3>> Gait;
	FCatAnimLayer Action;
	float ActionWeight = 0.f;
	FCatAnimLayer Upper;
	float UpperWeight = 0.f;
	// procedural
	float PelvisPitchDeg = 0.f;
	float BankDeg = 0.f;
	float BodyDropCm = 0.f;
	float HeadYawDeg = 0.f;
	float HeadPitchDeg = 0.f;
	float IKAlpha = 0.f;
	float PawOffsetCm[4] = { 0, 0, 0, 0 }; // L front, R front, L hind, R hind (component-space Z)
};

USTRUCT()
struct CATSIMULATOR_API FCatAnimInstanceProxy : public FAnimInstanceProxy
{
	GENERATED_BODY()

	FCatAnimInstanceProxy() = default;
	explicit FCatAnimInstanceProxy(UAnimInstance* InAnimInstance) : FAnimInstanceProxy(InAnimInstance) {}

	virtual void PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds) override;
	virtual bool Evaluate(FPoseContext& Output) override;
	virtual void CacheBones() override;

private:
	void ExtractLayer(const FCatAnimLayer& Layer, FPoseContext& Out) const;
	void EvaluateBase(FPoseContext& Output);
	void ApplyProcedural(FPoseContext& Output);
	void RebuildBoneCache();
	FTransform ComputeCS(const FCompactPose& Pose, FCompactPoseBoneIndex Index) const;

	FCatAnimSnapshot Snap;

	// bone cache (compact indices, -1 when not required at this LOD)
	enum EBone { Root, Pelvis, Spine02, Chest, Neck, Head, UpperArmL, ForearmL, PawL, UpperArmR, ForearmR, PawR, ThighL, ShinL, HockL, ThighR, ShinR, HockR, BoneCount };
	int32 BoneIdx[BoneCount];
	TArray<float> UpperMask;
	FVector ForwardCS = FVector(0, 1, 0);
	FVector RightCS = FVector(1, 0, 0);
	uint32 CachedSerial = MAX_uint32;
	bool bBonesValid = false;
};

UCLASS(Transient, NotBlueprintable)
class CATSIMULATOR_API UCatAnimInstance : public UAnimInstance
{
	GENERATED_BODY()
	friend struct FCatAnimInstanceProxy;

public:
	void SetProfile(UCatProfileDataAsset* InProfile);

	/** Full-body base posture clip (looping or holding last frame). */
	void PlayBase(ECatClip Clip, float BlendTime = 0.25f, float PlayRate = 1.f, bool bRestart = false);
	/** Return to the speed-driven locomotion blend (idle/walk/trot/gallop, crouch, airborne). */
	void PlayLocomotion(float BlendTime = 0.2f);
	/** Seek the active base clip (seconds) and drop the cross-fade so only it contributes. */
	void SetBaseTime(float Time);
	/** Full-body one-shot over the base; returns the clip length in seconds (0 if missing). */
	float PlayAction(ECatClip Clip, float BlendIn = 0.08f, float BlendOut = 0.15f, float PlayRate = 1.f);
	void StopAction(float BlendOut = 0.15f);
	/** Keep the current action at its last frame (no automatic blend-out) until StopAction or another action. */
	void HoldAction() { bHoldAction = true; }
	/** Upper-body masked one-shot (Spine_02..Chest..Paw_L/R). */
	float PlayUpperBody(ECatClip Clip, float PlayRate = 1.f);

	float GetClipLength(ECatClip Clip) const;
	bool HasClip(ECatClip Clip) const { return ClipTable[(int32)Clip] != nullptr; }
	int32 NumResolvedClips() const;
	ECatClip GetBaseClip() const { return CurrentBaseClip; }
	bool IsLocomotionBase() const { return bLocomotionBase; }
	bool IsActionPlaying() const { return Action.Seq && Action.Target > 0.f; }
	/** Verification: the procedural body tilt (deg, + nose up) and drop (cm) this frame. */
	float GetPelvisPitch() const { return PelvisPitch; }
	float GetBodyDrop() const { return BodyDrop; }
	ECatClip GetActionClip() const { return IsActionPlaying() ? Action.Clip : ECatClip::MAX; }
	float GetActionTimeRemaining() const;

	// Inputs written by ACatCharacter each tick
	float Speed = 0.f;
	bool bCrouching = false;
	bool bFalling = false;
	float VerticalSpeed = 0.f;
	float YawRateDegPerSec = 0.f;
	FVector LookAtTarget = FVector::ZeroVector;
	bool bHasLookAt = false;
	bool bEnableIK = true;

protected:
	virtual void NativeInitializeAnimation() override;
	virtual void NativeUpdateAnimation(float DeltaSeconds) override;
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
	virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;

private:
	void AdvanceLayer(FCatAnimLayer& L, float Dt) const;
	void UpdateLocomotion(float Dt);
	void UpdateProcedural(float Dt);
	/** cat.MotionFixes 0: the old tilt, from traces at the animated paws (which the tilt itself moves). */
	void UpdateProceduralLegacy(float Dt);
	/** The paws' reference-pose positions (mesh component space): fixed ground-sample points under the body. */
	bool EnsureRefPaws();

	UPROPERTY(Transient)
	TObjectPtr<UCatProfileDataAsset> Profile;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> ClipTable;

	TArray<FCatAnimLayer, TInlineAllocator<6>> Base;
	TArray<FCatGaitSample, TInlineAllocator<3>> Gait;
	FCatAnimLayer Action;
	FCatAnimLayer Upper;
	ECatClip CurrentBaseClip = ECatClip::MAX;
	bool bLocomotionBase = true;
	float GaitPhase = 0.f;
	float IdleTime = 0.f;
	ECatClip AirClip = ECatClip::Jump_Apex_Glide;
	float ActionBlendOut = 0.15f;
	bool bHoldAction = false;

	// procedural state (game thread)
	float PelvisPitch = 0.f;
	float Bank = 0.f;
	float BodyDrop = 0.f;
	float HeadYaw = 0.f;
	float HeadPitch = 0.f;
	float IKAlpha = 0.f;
	float PawOffset[4] = { 0, 0, 0, 0 };
	float TiltAlpha = 0.f;
	float PitchVel = 0.f;
	float DropVel = 0.f;
	FVector RefPawCS[4];
	TWeakObjectPtr<const USkeletalMesh> RefPawMesh;
};
