#include "CatAnimInstance.h"
#include "CatProfileDataAsset.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "AnimationRuntime.h"
#include "TwoBoneIK.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "CollisionQueryParams.h"
#include "CatTypes.h"
#include "Engine/SkeletalMesh.h"
#include "ReferenceSkeleton.h"

// =============================================================================================
// Game thread
// =============================================================================================

void UCatAnimInstance::NativeInitializeAnimation()
{
	Super::NativeInitializeAnimation();
	if (ClipTable.Num() != (int32)ECatClip::MAX)
	{
		ClipTable.SetNum((int32)ECatClip::MAX);
	}
	if (Base.Num() == 0)
	{
		PlayLocomotion(0.f);
	}
}

void UCatAnimInstance::SetProfile(UCatProfileDataAsset* InProfile)
{
	Profile = InProfile;
	ClipTable.SetNum((int32)ECatClip::MAX);
	for (int32 I = 0; I < (int32)ECatClip::MAX; ++I)
	{
		ClipTable[I] = InProfile ? InProfile->ResolveClip((ECatClip)I) : nullptr;
	}
	UE_LOG(LogCatSim, Log, TEXT("CatAnimInstance: %s resolved %d / %d clips"),
		InProfile ? *InProfile->GetName() : TEXT("<none>"), NumResolvedClips(), (int32)ECatClip::MAX);
	Base.Reset();
	PlayLocomotion(0.f);
}

int32 UCatAnimInstance::NumResolvedClips() const
{
	int32 N = 0;
	for (const TObjectPtr<UAnimSequence>& S : ClipTable)
	{
		N += S ? 1 : 0;
	}
	return N;
}

float UCatAnimInstance::GetClipLength(ECatClip Clip) const
{
	const int32 I = (int32)Clip;
	return (ClipTable.IsValidIndex(I) && ClipTable[I]) ? ClipTable[I]->GetPlayLength() : 0.f;
}

void UCatAnimInstance::PlayBase(ECatClip Clip, float BlendTime, float PlayRate, bool bRestart)
{
	const int32 I = (int32)Clip;
	if (!ClipTable.IsValidIndex(I) || !ClipTable[I])
	{
		return;
	}
	if (!bLocomotionBase && CurrentBaseClip == Clip && !bRestart && Base.Num() && Base.Last().Clip == Clip && Base.Last().Target > 0.f)
	{
		Base.Last().Rate = PlayRate;
		return;
	}
	for (FCatAnimLayer& L : Base)
	{
		L.Target = 0.f;
		L.BlendSpeed = BlendTime > 0.f ? 1.f / BlendTime : 1000.f;
	}
	FCatAnimLayer NewLayer;
	NewLayer.Seq = ClipTable[I];
	NewLayer.Clip = Clip;
	NewLayer.Rate = PlayRate;
	NewLayer.bLoop = CatClips::IsLooping(Clip);
	NewLayer.Weight = (BlendTime > 0.f && Base.Num() > 0) ? 0.f : 1.f;
	NewLayer.Target = 1.f;
	NewLayer.BlendSpeed = BlendTime > 0.f ? 1.f / BlendTime : 1000.f;
	if (Base.Num() >= 5)
	{
		Base.RemoveAt(0);
	}
	Base.Add(NewLayer);
	CurrentBaseClip = Clip;
	bLocomotionBase = false;
}

void UCatAnimInstance::SetBaseTime(float Time)
{
	if (Base.Num() == 0)
	{
		return;
	}
	FCatAnimLayer L = Base.Last();
	L.Time = L.Seq ? FMath::Clamp(Time, 0.f, L.Seq->GetPlayLength()) : 0.f;
	L.Weight = 1.f;
	L.Target = 1.f;
	Base.Reset();
	Base.Add(L);
}

void UCatAnimInstance::PlayLocomotion(float BlendTime)
{
	if (bLocomotionBase && Base.Num() && Base.Last().bLocomotion && Base.Last().Target > 0.f)
	{
		return;
	}
	for (FCatAnimLayer& L : Base)
	{
		L.Target = 0.f;
		L.BlendSpeed = BlendTime > 0.f ? 1.f / BlendTime : 1000.f;
	}
	// Revive an existing (fading) locomotion layer to avoid pops
	for (int32 I = 0; I < Base.Num(); ++I)
	{
		if (Base[I].bLocomotion)
		{
			FCatAnimLayer L = Base[I];
			Base.RemoveAt(I);
			L.Target = 1.f;
			Base.Add(L);
			bLocomotionBase = true;
			CurrentBaseClip = ECatClip::MAX;
			return;
		}
	}
	FCatAnimLayer L;
	L.bLocomotion = true;
	L.Weight = (BlendTime > 0.f && Base.Num() > 0) ? 0.f : 1.f;
	L.Target = 1.f;
	L.BlendSpeed = BlendTime > 0.f ? 1.f / BlendTime : 1000.f;
	if (Base.Num() >= 5)
	{
		Base.RemoveAt(0);
	}
	Base.Add(L);
	bLocomotionBase = true;
	CurrentBaseClip = ECatClip::MAX;
}

float UCatAnimInstance::PlayAction(ECatClip Clip, float BlendIn, float BlendOut, float PlayRate)
{
	const int32 I = (int32)Clip;
	if (!ClipTable.IsValidIndex(I) || !ClipTable[I])
	{
		return 0.f;
	}
	const bool bWasPlaying = Action.Seq && Action.Weight > 0.01f;
	Action.Seq = ClipTable[I];
	Action.Clip = Clip;
	Action.Time = 0.f;
	Action.Rate = FMath::Max(0.05f, PlayRate);
	Action.bLoop = false;
	Action.Weight = bWasPlaying ? Action.Weight : 0.f;
	Action.Target = 1.f;
	Action.BlendSpeed = BlendIn > 0.f ? 1.f / BlendIn : 1000.f;
	ActionBlendOut = FMath::Max(0.01f, BlendOut);
	bHoldAction = false;
	return Action.Seq->GetPlayLength() / Action.Rate;
}

void UCatAnimInstance::StopAction(float BlendOut)
{
	bHoldAction = false;
	Action.Target = 0.f;
	Action.BlendSpeed = BlendOut > 0.f ? 1.f / BlendOut : 1000.f;
}

float UCatAnimInstance::GetActionTimeRemaining() const
{
	if (!Action.Seq || Action.Target <= 0.f)
	{
		return 0.f;
	}
	return FMath::Max(0.f, (Action.Seq->GetPlayLength() - Action.Time) / FMath::Max(0.05f, Action.Rate));
}

float UCatAnimInstance::PlayUpperBody(ECatClip Clip, float PlayRate)
{
	const int32 I = (int32)Clip;
	if (!ClipTable.IsValidIndex(I) || !ClipTable[I])
	{
		return 0.f;
	}
	Upper.Seq = ClipTable[I];
	Upper.Clip = Clip;
	Upper.Time = 0.f;
	Upper.Rate = PlayRate;
	Upper.bLoop = false;
	Upper.Target = 1.f;
	Upper.BlendSpeed = 1.f / 0.06f;
	return Upper.Seq->GetPlayLength() / FMath::Max(0.05f, PlayRate);
}

void UCatAnimInstance::AdvanceLayer(FCatAnimLayer& L, float Dt) const
{
	L.Weight = FMath::FInterpConstantTo(L.Weight, L.Target, Dt, L.BlendSpeed);
	if (!L.Seq)
	{
		return;
	}
	const float Len = L.Seq->GetPlayLength();
	L.Time += Dt * L.Rate;
	if (L.bLoop && Len > 0.f)
	{
		L.Time = FMath::Fmod(L.Time, Len);
		if (L.Time < 0.f)
		{
			L.Time += Len;
		}
	}
	else
	{
		L.Time = FMath::Clamp(L.Time, 0.f, Len);
	}
}

void UCatAnimInstance::NativeUpdateAnimation(float Dt)
{
	Super::NativeUpdateAnimation(Dt);
	if (ClipTable.Num() != (int32)ECatClip::MAX)
	{
		return;
	}
	for (FCatAnimLayer& L : Base)
	{
		AdvanceLayer(L, Dt);
	}
	Base.RemoveAll([](const FCatAnimLayer& L) { return L.Target <= 0.f && L.Weight <= 0.001f; });
	if (Base.Num() == 0)
	{
		PlayLocomotion(0.f);
	}

	UpdateLocomotion(Dt);

	if (Action.Seq)
	{
		AdvanceLayer(Action, Dt);
		const float Len = Action.Seq->GetPlayLength();
		if (Action.Target > 0.f && !bHoldAction && Action.Time >= Len - ActionBlendOut * Action.Rate)
		{
			Action.Target = 0.f;
			Action.BlendSpeed = 1.f / ActionBlendOut;
		}
		if (Action.Target <= 0.f && Action.Weight <= 0.001f)
		{
			Action.Seq = nullptr;
		}
	}
	if (Upper.Seq)
	{
		AdvanceLayer(Upper, Dt);
		const float Len = Upper.Seq->GetPlayLength();
		if (Upper.Target > 0.f && Upper.Time >= Len - 0.1f * Upper.Rate)
		{
			Upper.Target = 0.f;
			Upper.BlendSpeed = 1.f / 0.1f;
		}
		if (Upper.Target <= 0.f && Upper.Weight <= 0.001f)
		{
			Upper.Seq = nullptr;
		}
	}
	UpdateProcedural(Dt);
}

void UCatAnimInstance::UpdateLocomotion(float Dt)
{
	Gait.Reset();
	auto Seq = [this](ECatClip C) -> UAnimSequence* { return ClipTable[(int32)C]; };
	IdleTime += Dt;

	if (bFalling)
	{
		if (UAnimSequence* S = Seq(ECatClip::Jump_Apex_Glide))
		{
			FCatGaitSample G;
			G.Seq = S;
			G.Time = FMath::Fmod(IdleTime, FMath::Max(0.01f, S->GetPlayLength()));
			G.Weight = 1.f;
			Gait.Add(G);
		}
		return;
	}

	struct FPt { ECatClip Clip; float Speed; };
	static const FPt Stand[] = { { ECatClip::Idle_Stand, 0.f }, { ECatClip::Walk, 120.f }, { ECatClip::Trot, 280.f }, { ECatClip::Gallop_Run, 560.f } };
	static const FPt Crouch[] = { { ECatClip::Crouch_Idle, 0.f }, { ECatClip::Crouch_Stalk, 75.f } };
	const FPt* Pts = bCrouching ? Crouch : Stand;
	const int32 Num = bCrouching ? UE_ARRAY_COUNT(Crouch) : UE_ARRAY_COUNT(Stand);

	const float S = FMath::Max(0.f, Speed);
	int32 Seg = 0;
	while (Seg < Num - 2 && S > Pts[Seg + 1].Speed)
	{
		++Seg;
	}
	const float A = Pts[Seg].Speed;
	const float B = Pts[Seg + 1].Speed;
	float Alpha = FMath::Clamp((S - A) / FMath::Max(1.f, B - A), 0.f, 1.f);
	if (Seg == 0 && S < 6.f)
	{
		Alpha = 0.f;
	}

	// phase advance from the moving gait(s)
	float PhaseRate = 0.f;
	float MovingW = 0.f;
	for (int32 K = 0; K < 2; ++K)
	{
		const FPt& P = Pts[Seg + K];
		const float W = K == 0 ? 1.f - Alpha : Alpha;
		UAnimSequence* Sq = Seq(P.Clip);
		if (P.Speed > 0.f && Sq && W > 0.f)
		{
			const float RateScale = FMath::Clamp(S / P.Speed, 0.55f, 1.6f);
			PhaseRate += W * RateScale / FMath::Max(0.05f, Sq->GetPlayLength());
			MovingW += W;
		}
	}
	if (MovingW > 0.f)
	{
		GaitPhase = FMath::Fmod(GaitPhase + Dt * PhaseRate / MovingW, 1.f);
	}

	for (int32 K = 0; K < 2; ++K)
	{
		const FPt& P = Pts[Seg + K];
		const float W = K == 0 ? 1.f - Alpha : Alpha;
		UAnimSequence* Sq = Seq(P.Clip);
		if (!Sq || W <= 0.001f)
		{
			continue;
		}
		FCatGaitSample G;
		G.Seq = Sq;
		G.Weight = W;
		const float Len = FMath::Max(0.01f, Sq->GetPlayLength());
		G.Time = P.Speed > 0.f ? GaitPhase * Len : FMath::Fmod(IdleTime, Len);
		Gait.Add(G);
	}
}

void UCatAnimInstance::UpdateProceduralLegacy(float Dt)
{
	USkeletalMeshComponent* Mesh = GetSkelMeshComponent();
	AActor* Owner = GetOwningActor();
	UWorld* World = GetWorld();
	if (!Mesh || !Owner || !World || !World->IsGameWorld())
	{
		return;
	}
	static const FName PawBones[4] = { TEXT("Paw_L"), TEXT("Paw_R"), TEXT("HindPaw_L"), TEXT("HindPaw_R") };

	const bool bGroundIK = bEnableIK && !bFalling && Speed < 90.f && (bLocomotionBase || CurrentBaseClip == ECatClip::Idle_Sit
		|| CurrentBaseClip == ECatClip::Idle_Loaf || CurrentBaseClip == ECatClip::Idle_Stand);
	IKAlpha = FMath::FInterpTo(IKAlpha, bGroundIK ? 1.f : 0.f, Dt, 8.f);

	const float FeetZ = Mesh->GetComponentLocation().Z;
	const FVector Fwd = Owner->GetActorForwardVector().GetSafeNormal2D();
	FVector PawWorld[4];
	float Offs[4] = { 0, 0, 0, 0 };
	if (IKAlpha > 0.01f)
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(CatPawIK), false, Owner);
		for (int32 I = 0; I < 4; ++I)
		{
			PawWorld[I] = Mesh->GetBoneLocation(PawBones[I]);
			const FVector Start(PawWorld[I].X, PawWorld[I].Y, FeetZ + 22.f);
			const FVector End(PawWorld[I].X, PawWorld[I].Y, FeetZ - 32.f);
			FHitResult Hit;
			if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Q) && Hit.ImpactNormal.Z > 0.5f)
			{
				Offs[I] = FMath::Clamp(Hit.ImpactPoint.Z - FeetZ, -28.f, 12.f);
			}
		}
	}
	else
	{
		for (int32 I = 0; I < 4; ++I)
		{
			PawWorld[I] = Owner->GetActorLocation();
		}
	}

	float PitchTarget = 0.f;
	float DropTarget = 0.f;
	float Residual[4] = { 0, 0, 0, 0 };
	if (IKAlpha > 0.01f)
	{
		const float Front = 0.5f * (Offs[0] + Offs[1]);
		const float Hind = 0.5f * (Offs[2] + Offs[3]);
		const FVector FrontP = 0.5f * (PawWorld[0] + PawWorld[1]);
		const FVector HindP = 0.5f * (PawWorld[2] + PawWorld[3]);
		const float L = FMath::Max(12.f, FVector::Dist2D(FrontP, HindP));
		PitchTarget = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan2(Front - Hind, L)), -28.f, 28.f);
		const FVector Mid = 0.5f * (FrontP + HindP);
		const float SinP = FMath::Sin(FMath::DegreesToRadians(PitchTarget));
		float MinRes = 0.f;
		for (int32 I = 0; I < 4; ++I)
		{
			const float Along = FVector::DotProduct(PawWorld[I] - Mid, Fwd);
			Residual[I] = Offs[I] - Along * SinP;
			MinRes = FMath::Min(MinRes, Residual[I]);
		}
		DropTarget = FMath::Clamp(-MinRes * 0.5f, 0.f, 12.f);
		for (int32 I = 0; I < 4; ++I)
		{
			Residual[I] = FMath::Clamp(Residual[I] + DropTarget, -14.f, 10.f);
		}
	}
	PelvisPitch = FMath::FInterpTo(PelvisPitch, PitchTarget * IKAlpha, Dt, 10.f);
	BodyDrop = FMath::FInterpTo(BodyDrop, DropTarget * IKAlpha, Dt, 10.f);
	for (int32 I = 0; I < 4; ++I)
	{
		PawOffset[I] = FMath::FInterpTo(PawOffset[I], Residual[I] * IKAlpha, Dt, 14.f);
	}

	// subtle spine bank into turns
	const float BankTarget = bFalling ? 0.f : FMath::Clamp(YawRateDegPerSec * 0.018f, -8.f, 8.f) * FMath::Clamp(Speed / 200.f, 0.f, 1.f);
	Bank = FMath::FInterpTo(Bank, BankTarget, Dt, 6.f);

	// head look-at
	float YawT = 0.f, PitchT = 0.f;
	if (bHasLookAt)
	{
		const FVector HeadW = Mesh->GetBoneLocation(TEXT("Head"));
		const FVector D = LookAtTarget - HeadW;
		if (!D.IsNearlyZero())
		{
			const FRotator R = D.Rotation();
			YawT = FMath::Clamp(FMath::FindDeltaAngleDegrees(Owner->GetActorRotation().Yaw, R.Yaw), -55.f, 55.f);
			PitchT = FMath::Clamp(R.Pitch, -25.f, 30.f);
		}
	}
	HeadYaw = FMath::FInterpTo(HeadYaw, YawT, Dt, 6.f);
	HeadPitch = FMath::FInterpTo(HeadPitch, PitchT, Dt, 6.f);
}

bool UCatAnimInstance::EnsureRefPaws()
{
	const USkeletalMeshComponent* Mesh = GetSkelMeshComponent();
	const USkeletalMesh* M = Mesh ? Mesh->GetSkeletalMeshAsset() : nullptr;
	if (!M)
	{
		return false;
	}
	if (RefPawMesh.Get() == M)
	{
		return true;
	}
	static const FName PawBones[4] = { TEXT("Paw_L"), TEXT("Paw_R"), TEXT("HindPaw_L"), TEXT("HindPaw_R") };
	const FReferenceSkeleton& Ref = M->GetRefSkeleton();
	for (int32 I = 0; I < 4; ++I)
	{
		int32 B = Ref.FindBoneIndex(PawBones[I]);
		if (B == INDEX_NONE)
		{
			return false;
		}
		FTransform T = FTransform::Identity;
		while (B != INDEX_NONE)
		{
			T = T * Ref.GetRefBonePose()[B];
			B = Ref.GetParentIndex(B);
		}
		RefPawCS[I] = T.GetLocation();
	}
	RefPawMesh = M;
	return true;
}

void UCatAnimInstance::UpdateProcedural(float Dt)
{
	if (!CatMotion::FixesEnabled())
	{
		UpdateProceduralLegacy(Dt);
		return;
	}
	USkeletalMeshComponent* Mesh = GetSkelMeshComponent();
	AActor* Owner = GetOwningActor();
	UWorld* World = GetWorld();
	if (!Mesh || !Owner || !World || !World->IsGameWorld() || !EnsureRefPaws() || Dt <= 0.f)
	{
		return;
	}
	static const FName PawBones[4] = { TEXT("Paw_L"), TEXT("Paw_R"), TEXT("HindPaw_L"), TEXT("HindPaw_R") };
	// The body tilts onto the ground whenever it stands or walks on it; the paws reach for it only at low speed (a paw in
	// mid-stride is in the air), faded over a speed range instead of switched at one speed.
	const bool bGround = bEnableIK && !bFalling && (bLocomotionBase || CurrentBaseClip == ECatClip::Idle_Sit
		|| CurrentBaseClip == ECatClip::Idle_Loaf || CurrentBaseClip == ECatClip::Idle_Stand);
	TiltAlpha = FMath::FInterpTo(TiltAlpha, bGround ? 1.f : 0.f, Dt, 8.f);
	const float PawWant = bGround ? 1.f - FMath::SmoothStep(60.f, 170.f, Speed) : 0.f;
	IKAlpha = FMath::FInterpTo(IKAlpha, PawWant, Dt, 8.f);

	const FTransform MeshTM = Mesh->GetComponentTransform();
	const float FeetZ = MeshTM.GetLocation().Z;
	const FVector Fwd = Owner->GetActorForwardVector().GetSafeNormal2D();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatPawIK), false, Owner);
	// ground height under a point (cm, relative to the feet): a small sphere rolls over step edges instead of jumping
	auto Ground = [&](const FVector& P, float Radius, float& OutZ)
	{
		FHitResult Hit;
		const FVector Start(P.X, P.Y, FeetZ + 24.f);
		const FVector End(P.X, P.Y, FeetZ - 34.f);
		if (World->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(Radius), Q)
			&& !Hit.bStartPenetrating && Hit.ImpactNormal.Z > 0.3f)
		{
			OutZ = FMath::Clamp((float)(Hit.Location.Z - Radius) - FeetZ, -30.f, 14.f);
			return true;
		}
		return false;
	};

	float PitchTarget = 0.f;
	float DropTarget = 0.f;
	float Residual[4] = { 0, 0, 0, 0 };
	if (TiltAlpha > 0.01f)
	{
		// fixed sample points: the reference-pose paws carried by the actor (not the animated, tilted, IK'd paws), each
		// end averaged over ~one tread so a staircase reads as its slope
		const FVector FrontP = MeshTM.TransformPosition(0.5f * (RefPawCS[0] + RefPawCS[1]));
		const FVector HindP = MeshTM.TransformPosition(0.5f * (RefPawCS[2] + RefPawCS[3]));
		const float L = FMath::Max(12.f, (float)FVector::Dist2D(FrontP, HindP));
		auto EndHeight = [&](const FVector& P, float& OutZ)
		{
			float Sum = 0.f;
			int32 N = 0;
			for (int32 K = -2; K <= 2; ++K)
			{
				float Z;
				if (Ground(P + Fwd * (6.f * (float)K), 4.f, Z))
				{
					Sum += Z;
					++N;
				}
			}
			OutZ = N ? Sum / (float)N : 0.f;
			return N > 0;
		};
		float Front = 0.f, Hind = 0.f;
		const bool bF = EndHeight(FrontP, Front);
		const bool bH = EndHeight(HindP, Hind);
		if (bF && bH)
		{
			PitchTarget = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan2(Front - Hind, L)), -40.f, 40.f);
		}
		// per paw: the animated paw (its stride), onto the ground under it, less what the body tilt already gives it
		const FVector Mid = 0.5f * (FrontP + HindP);
		const float SinP = FMath::Sin(FMath::DegreesToRadians(PitchTarget));
		float MinRes = 0.f;
		for (int32 I = 0; I < 4; ++I)
		{
			const FVector PawW = Mesh->GetBoneLocation(PawBones[I]);
			float Off = 0.f;
			Ground(PawW, 2.5f, Off);
			const float Along = FVector::DotProduct(PawW - Mid, Fwd);
			Residual[I] = Off - Along * SinP;
			MinRes = FMath::Min(MinRes, Residual[I]);
		}
		DropTarget = FMath::Clamp(-MinRes * 0.5f, 0.f, 12.f);
		for (int32 I = 0; I < 4; ++I)
		{
			Residual[I] = FMath::Clamp(Residual[I] + DropTarget, -14.f, 10.f);
		}
	}
	// critically damped springs with a rate cap: no overshoot, no snapping
	auto Spring = [Dt](float& X, float& V, float Target, float Omega, float MaxRate)
	{
		const float Acc = Omega * Omega * (Target - X) - 2.f * Omega * V;
		V = FMath::Clamp(V + Acc * Dt, -MaxRate, MaxRate);
		X += V * Dt;
	};
	Spring(PelvisPitch, PitchVel, PitchTarget * TiltAlpha, 11.f, 160.f);
	Spring(BodyDrop, DropVel, DropTarget * TiltAlpha, 11.f, 80.f);
	for (int32 I = 0; I < 4; ++I)
	{
		PawOffset[I] = FMath::FInterpTo(PawOffset[I], Residual[I] * IKAlpha, Dt, 14.f);
	}

	const float BankTarget = bFalling ? 0.f : FMath::Clamp(YawRateDegPerSec * 0.018f, -8.f, 8.f) * FMath::Clamp(Speed / 200.f, 0.f, 1.f);
	Bank = FMath::FInterpTo(Bank, BankTarget, Dt, 6.f);
	float YawT = 0.f, PitchT = 0.f;
	if (bHasLookAt)
	{
		const FVector HeadW = Mesh->GetBoneLocation(TEXT("Head"));
		const FVector D = LookAtTarget - HeadW;
		if (!D.IsNearlyZero())
		{
			const FRotator R = D.Rotation();
			YawT = FMath::Clamp(FMath::FindDeltaAngleDegrees(Owner->GetActorRotation().Yaw, R.Yaw), -55.f, 55.f);
			PitchT = FMath::Clamp(R.Pitch, -25.f, 30.f);
		}
	}
	HeadYaw = FMath::FInterpTo(HeadYaw, YawT, Dt, 6.f);
	HeadPitch = FMath::FInterpTo(HeadPitch, PitchT, Dt, 6.f);
}

FAnimInstanceProxy* UCatAnimInstance::CreateAnimInstanceProxy()
{
	return new FCatAnimInstanceProxy(this);
}

void UCatAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
	delete static_cast<FCatAnimInstanceProxy*>(InProxy);
}

// =============================================================================================
// Worker thread
// =============================================================================================

void FCatAnimInstanceProxy::PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds)
{
	FAnimInstanceProxy::PreUpdate(InAnimInstance, DeltaSeconds);
	const UCatAnimInstance* I = CastChecked<UCatAnimInstance>(InAnimInstance);
	Snap.Base = I->Base;
	Snap.Gait = I->Gait;
	Snap.Action = I->Action;
	Snap.ActionWeight = I->Action.Seq ? I->Action.Weight : 0.f;
	Snap.Upper = I->Upper;
	Snap.UpperWeight = I->Upper.Seq ? I->Upper.Weight : 0.f;
	Snap.PelvisPitchDeg = I->PelvisPitch;
	Snap.BankDeg = I->Bank;
	Snap.BodyDropCm = I->BodyDrop;
	Snap.HeadYawDeg = I->HeadYaw;
	Snap.HeadPitchDeg = I->HeadPitch;
	Snap.IKAlpha = I->IKAlpha;
	for (int32 K = 0; K < 4; ++K)
	{
		Snap.PawOffsetCm[K] = I->PawOffset[K];
	}
}

void FCatAnimInstanceProxy::CacheBones()
{
	FAnimInstanceProxy::CacheBones();
	CachedSerial = MAX_uint32;
}

void FCatAnimInstanceProxy::RebuildBoneCache()
{
	const FBoneContainer& BC = GetRequiredBones();
	CachedSerial = BC.GetSerialNumber();
	static const FName Names[BoneCount] = {
		"Root", "Pelvis", "Spine_02", "Chest", "Neck", "Head",
		"UpperArm_L", "Forearm_L", "Paw_L", "UpperArm_R", "Forearm_R", "Paw_R",
		"Thigh_L", "Shin_L", "Hock_L", "Thigh_R", "Shin_R", "Hock_R" };
	bBonesValid = true;
	for (int32 B = 0; B < BoneCount; ++B)
	{
		const int32 MeshIdx = BC.GetPoseBoneIndexForBoneName(Names[B]);
		BoneIdx[B] = MeshIdx != INDEX_NONE ? BC.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIdx)).GetInt() : INDEX_NONE;
		if (B <= Head && BoneIdx[B] == INDEX_NONE)
		{
			bBonesValid = false;
		}
	}

	FCompactPose Ref;
	Ref.SetBoneContainer(&BC);
	Ref.ResetToRefPose();
	const int32 NumBones = Ref.GetNumBones();

	// upper-body mask: Chest and all descendants = 1, Spine_02 = 0.5
	UpperMask.Init(0.f, NumBones);
	for (int32 C = 0; C < NumBones; ++C)
	{
		FCompactPoseBoneIndex Idx(C);
		float W = 0.f;
		while (Idx.IsValid())
		{
			if (Idx.GetInt() == BoneIdx[Chest])
			{
				W = 1.f;
				break;
			}
			Idx = Ref.GetParentBoneIndex(Idx);
		}
		if (C == BoneIdx[Spine02])
		{
			W = 0.5f;
		}
		UpperMask[C] = W;
	}

	if (bBonesValid)
	{
		const FVector P = ComputeCS(Ref, FCompactPoseBoneIndex(BoneIdx[Pelvis])).GetLocation();
		const FVector H = ComputeCS(Ref, FCompactPoseBoneIndex(BoneIdx[Head])).GetLocation();
		ForwardCS = FVector(H.X - P.X, H.Y - P.Y, 0.f).GetSafeNormal();
		if (ForwardCS.IsNearlyZero())
		{
			ForwardCS = FVector(0, 1, 0);
		}
		RightCS = FVector::UpVector ^ ForwardCS;
	}
}

FTransform FCatAnimInstanceProxy::ComputeCS(const FCompactPose& Pose, FCompactPoseBoneIndex Index) const
{
	FTransform T = Pose[Index];
	FCompactPoseBoneIndex P = Pose.GetParentBoneIndex(Index);
	while (P.IsValid())
	{
		T = T * Pose[P];
		P = Pose.GetParentBoneIndex(P);
	}
	return T;
}

void FCatAnimInstanceProxy::ExtractLayer(const FCatAnimLayer& Layer, FPoseContext& Out) const
{
	if (!Layer.Seq)
	{
		Out.ResetToRefPose();
		return;
	}
	FAnimationPoseData PoseData(Out);
	const FAnimExtractContext Ctx(static_cast<double>(Layer.Time), false, FDeltaTimeRecord(), Layer.bLoop);
	Layer.Seq->GetAnimationPose(PoseData, Ctx);
}

void FCatAnimInstanceProxy::EvaluateBase(FPoseContext& Output)
{
	float Accum = 0.f;
	bool bFirst = true;
	for (const FCatAnimLayer& L : Snap.Base)
	{
		const float W = L.Weight;
		if (W <= 0.001f)
		{
			continue;
		}
		FPoseContext Tmp(Output);
		if (L.bLocomotion)
		{
			// blend gait samples
			float GAccum = 0.f;
			bool bGFirst = true;
			for (const FCatGaitSample& G : Snap.Gait)
			{
				if (!G.Seq || G.Weight <= 0.001f)
				{
					continue;
				}
				FCatAnimLayer GL;
				GL.Seq = G.Seq;
				GL.Time = G.Time;
				GL.bLoop = true;
				if (bGFirst)
				{
					ExtractLayer(GL, Tmp);
					bGFirst = false;
				}
				else
				{
					FPoseContext GTmp(Output);
					ExtractLayer(GL, GTmp);
					FAnimationPoseData A(Tmp);
					FAnimationRuntime::BlendTwoPosesTogetherInPlace(A, FAnimationPoseData(GTmp), GAccum / (GAccum + G.Weight));
				}
				GAccum += G.Weight;
			}
			if (bGFirst)
			{
				Tmp.ResetToRefPose();
			}
		}
		else
		{
			ExtractLayer(L, Tmp);
		}

		if (bFirst)
		{
			Output.Pose.CopyBonesFrom(Tmp.Pose);
			Output.Curve.CopyFrom(Tmp.Curve);
			Output.CustomAttributes.CopyFrom(Tmp.CustomAttributes);
			bFirst = false;
		}
		else
		{
			FAnimationPoseData Out(Output);
			FAnimationRuntime::BlendTwoPosesTogetherInPlace(Out, FAnimationPoseData(Tmp), Accum / (Accum + W));
		}
		Accum += W;
	}
	if (bFirst)
	{
		Output.ResetToRefPose();
	}
}

bool FCatAnimInstanceProxy::Evaluate(FPoseContext& Output)
{
	if (GetRequiredBones().GetSerialNumber() != CachedSerial)
	{
		RebuildBoneCache();
	}

	EvaluateBase(Output);

	if (Snap.Action.Seq && Snap.ActionWeight > 0.001f)
	{
		FPoseContext ActionPose(Output);
		ExtractLayer(Snap.Action, ActionPose);
		FAnimationPoseData Out(Output);
		FAnimationRuntime::BlendTwoPosesTogetherInPlace(Out, FAnimationPoseData(ActionPose), 1.f - FMath::Clamp(Snap.ActionWeight, 0.f, 1.f));
	}

	if (Snap.Upper.Seq && Snap.UpperWeight > 0.001f && UpperMask.Num() == Output.Pose.GetNumBones())
	{
		FPoseContext UpperPose(Output);
		ExtractLayer(Snap.Upper, UpperPose);
		FPoseContext BasePose(Output);
		BasePose.Pose.CopyBonesFrom(Output.Pose);
		BasePose.Curve.CopyFrom(Output.Curve);
		BasePose.CustomAttributes.CopyFrom(Output.CustomAttributes);
		TArray<float> W;
		W.SetNumUninitialized(UpperMask.Num());
		for (int32 I = 0; I < UpperMask.Num(); ++I)
		{
			W[I] = UpperMask[I] * FMath::Clamp(Snap.UpperWeight, 0.f, 1.f);
		}
		FAnimationPoseData Out(Output);
		FAnimationRuntime::BlendTwoPosesTogetherPerBone(FAnimationPoseData(BasePose), FAnimationPoseData(UpperPose), W, Out);
	}

	ApplyProcedural(Output);
	return true;
}

void FCatAnimInstanceProxy::ApplyProcedural(FPoseContext& Output)
{
	if (!bBonesValid)
	{
		return;
	}
	FCompactPose& P = Output.Pose;
	auto Idx = [this](EBone B) { return FCompactPoseBoneIndex(BoneIdx[B]); };
	const FVector PitchAxis = ForwardCS ^ FVector::UpVector; // +angle raises the nose

	// 1) Pelvis pitch onto slopes/stairs + bank into turns + body drop
	if (FMath::Abs(Snap.PelvisPitchDeg) > 0.01f || FMath::Abs(Snap.BankDeg) > 0.01f || Snap.BodyDropCm > 0.01f)
	{
		const FCompactPoseBoneIndex Pel = Idx(Pelvis);
		const FCompactPoseBoneIndex Par = P.GetParentBoneIndex(Pel);
		const FTransform ParCS = Par.IsValid() ? ComputeCS(P, Par) : FTransform::Identity;
		FTransform PelCS = P[Pel] * ParCS;
		const FQuat Q = FQuat(PitchAxis, FMath::DegreesToRadians(Snap.PelvisPitchDeg)) * FQuat(-ForwardCS, FMath::DegreesToRadians(Snap.BankDeg));
		PelCS.SetRotation((Q * PelCS.GetRotation()).GetNormalized());
		PelCS.AddToTranslation(FVector(0, 0, -Snap.BodyDropCm));
		P[Pel] = PelCS.GetRelativeTransform(ParCS);
		P[Pel].NormalizeRotation();
	}

	// 2) Head look-at
	if (FMath::Abs(Snap.HeadYawDeg) > 0.1f || FMath::Abs(Snap.HeadPitchDeg) > 0.1f)
	{
		const FCompactPoseBoneIndex H = Idx(Head);
		const FCompactPoseBoneIndex N = Idx(Neck);
		const FTransform NeckCS = ComputeCS(P, N);
		FTransform HeadCS = P[H] * NeckCS;
		const FQuat Q = FQuat(FVector::UpVector, FMath::DegreesToRadians(Snap.HeadYawDeg)) * FQuat(PitchAxis, FMath::DegreesToRadians(Snap.HeadPitchDeg * 0.6f));
		HeadCS.SetRotation((Q * HeadCS.GetRotation()).GetNormalized());
		P[H] = HeadCS.GetRelativeTransform(NeckCS);
		P[H].NormalizeRotation();
	}

	// 3) 4-paw two-bone IK onto the traced ground
	if (Snap.IKAlpha > 0.01f)
	{
		const EBone Chains[4][3] = { { UpperArmL, ForearmL, PawL }, { UpperArmR, ForearmR, PawR }, { ThighL, ShinL, HockL }, { ThighR, ShinR, HockR } };
		for (int32 L = 0; L < 4; ++L)
		{
			const float Off = Snap.PawOffsetCm[L];
			if (FMath::Abs(Off) < 0.05f || BoneIdx[Chains[L][0]] == INDEX_NONE || BoneIdx[Chains[L][1]] == INDEX_NONE || BoneIdx[Chains[L][2]] == INDEX_NONE)
			{
				continue;
			}
			const FCompactPoseBoneIndex A = Idx(Chains[L][0]);
			const FCompactPoseBoneIndex B = Idx(Chains[L][1]);
			const FCompactPoseBoneIndex C = Idx(Chains[L][2]);
			const FCompactPoseBoneIndex PA = P.GetParentBoneIndex(A);
			const FTransform ParCS = PA.IsValid() ? ComputeCS(P, PA) : FTransform::Identity;
			FTransform ACS = P[A] * ParCS;
			FTransform BCS = P[B] * ACS;
			FTransform CCS = P[C] * BCS;
			const FVector Effector = CCS.GetLocation() + FVector(0, 0, Off);
			const FVector Mid = 0.5f * (ACS.GetLocation() + CCS.GetLocation());
			FVector Bend = BCS.GetLocation() - Mid;
			if (Bend.SizeSquared() < 0.01f)
			{
				Bend = (L < 2 ? -ForwardCS : ForwardCS) * 5.f;
			}
			const FVector JointTarget = BCS.GetLocation() + Bend * 2.f;
			AnimationCore::SolveTwoBoneIK(ACS, BCS, CCS, JointTarget, Effector, false, 1.0, 1.0);
			P[A] = ACS.GetRelativeTransform(ParCS);
			P[B] = BCS.GetRelativeTransform(ACS);
			P[C] = CCS.GetRelativeTransform(BCS);
			P[A].NormalizeRotation();
			P[B].NormalizeRotation();
			P[C].NormalizeRotation();
		}
	}
}
