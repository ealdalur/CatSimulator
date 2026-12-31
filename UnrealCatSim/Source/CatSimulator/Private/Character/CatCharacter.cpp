#include "CatCharacter.h"
#include "CatGraphicsSubsystem.h"
#include "CatAnimInstance.h"
#include "CatBodyClearanceComponent.h"
#include "CatProfileDataAsset.h"
#include "CatJumpComponent.h"
#include "CatPawSwipeComponent.h"
#include "CatCombatComponent.h"
#include "CatSocialComponent.h"
#include "CatSpringArmComponent.h"
#include "CatSynthComponent.h"
#include "CatEventSubsystem.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "ReferenceSkeleton.h"
#include "GroomAsset.h"
#include "GroomBindingAsset.h"
#include "GroomComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "UObject/ConstructorHelpers.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "SceneInterface.h"

// Diagnostic switch for the "charged with light" glow (a cat that walked through the sunshine lit the floor and walls
// around her indoors for a while, then it faded). Off, the cats leave Lumen's GI scene in the Lumen mode
// (bAffectDynamicIndirectLighting); the engine then also leaves them out of the ray-traced reflections (floors, mirrors),
// so on is the default and off is for telling whether the glow comes through Lumen's cached lighting of the cat.
static void RefreshAllCatsFur(IConsoleVariable*)
{
	if (!GEngine)
	{
		return;
	}
	for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
	{
		if (UWorld* W = Ctx.World())
		{
			for (TActorIterator<ACatCharacter> It(W); It; ++It)
			{
				It->RefreshFur();
			}
		}
	}
}

// Diagnostic for the same glow: throws away the cats' Lumen surface-cache cards so they are captured and lit afresh.
static FAutoConsoleCommandWithWorld CmdRecaptureCats(
	TEXT("cat.gfx.RecaptureCats"),
	TEXT("Rebuild the cats' Lumen surface cache (cards and their cached lighting)."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (!World || !World->Scene)
		{
			return;
		}
		for (TActorIterator<ACatCharacter> It(World); It; ++It)
		{
			if (It->GetMesh())
			{
				World->Scene->InvalidateLumenSurfaceCache_GameThread(It->GetMesh());
			}
		}
	}));

static TAutoConsoleVariable<int32> CVarCatsInLumenGI(
	TEXT("cat.gfx.CatsInLumenGI"), 1,
	TEXT("1 (default): the cats take part in Lumen's GI and its ray-traced reflections. 0: only in the path tracer - a diagnostic; ")
	TEXT("it also takes them out of the reflections on floors and in mirrors."),
	FConsoleVariableDelegate::CreateStatic(&RefreshAllCatsFur));

ACatCharacter::ACatCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryActorTick.bCanEverTick = true;

	UCapsuleComponent* Capsule = GetCapsuleComponent();
	Capsule->InitCapsuleSize(10.f, 13.f);
	Capsule->SetCollisionProfileName(TEXT("CatPawn"));

	bUseControllerRotationYaw = false;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;

	UCharacterMovementComponent* Move = GetCharacterMovement();
	Move->bOrientRotationToMovement = true;
	Move->RotationRate = FRotator(0.f, 720.f, 0.f);
	Move->MaxWalkSpeed = TrotSpeed;
	Move->MaxWalkSpeedCrouched = StalkSpeed;
	Move->MaxAcceleration = 1800.f;
	Move->BrakingDecelerationWalking = 1600.f;
	Move->GroundFriction = 9.f;
	Move->MaxStepHeight = 23.f;
	Move->SetWalkableFloorAngle(50.f);
	Move->JumpZVelocity = 370.f;
	Move->AirControl = 0.35f;
	Move->GravityScale = CatGravity / 980.f;
	Move->bUseFlatBaseForFloorChecks = true;
	Move->bCanWalkOffLedgesWhenCrouching = true;
	Move->SetCrouchedHalfHeight(5.5f);
	Move->NavAgentProps.bCanCrouch = true;
	Move->NavAgentProps.bCanJump = true;
	Move->NavAgentProps.AgentRadius = 12.f;
	Move->NavAgentProps.AgentHeight = 28.f;
	Move->NavAgentProps.AgentStepHeight = 23.f;
	Move->bUseRVOAvoidance = false;
	Move->PerchRadiusThreshold = 3.f;
	Move->PerchAdditionalHeight = 6.f;
	Move->bMaintainHorizontalGroundVelocity = true;
	Move->bEnablePhysicsInteraction = true;
	Move->PushForceFactor = 120000.f;
	Move->InitialPushForceFactor = 300.f;
	Move->TouchForceFactor = 2.f;

	USkeletalMeshComponent* SK = GetMesh();
	SK->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SK->SetGenerateOverlapEvents(false);
	SK->SetRelativeLocation(FVector(0, 0, -13.f));
	SK->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	SK->bCastHiddenShadow = false;
	SK->SetAnimInstanceClass(UCatAnimInstance::StaticClass());
	SK->SetAnimationMode(EAnimationMode::AnimationBlueprint);

	CameraArm = CreateDefaultSubobject<UCatSpringArmComponent>(TEXT("CameraArm"));
	CameraArm->SetupAttachment(RootComponent);
	CameraArm->SetRelativeLocation(FVector(0, 0, 0.f));
	CameraArm->TargetArmLength = ArmIndoor;
	CameraArm->bUsePawnControlRotation = true;
	CameraArm->bEnableCameraLag = true;
	CameraArm->CameraLagSpeed = 14.f;
	CameraArm->CameraLagMaxDistance = 60.f;
	CameraArm->ProbeSize = StandProbeSize;
	CameraArm->ProbeChannel = ECC_Camera;
	CameraArm->bDoCollisionTest = true;
	CameraArm->SocketOffset = FVector(0, 0, 24.f);

	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
	FollowCamera->SetupAttachment(CameraArm, USpringArmComponent::SocketName);
	FollowCamera->bUsePawnControlRotation = false;
	FollowCamera->SetFieldOfView(BaseFOV);
	FollowCamera->PostProcessBlendWeight = 0.f;

	JumpComp = CreateDefaultSubobject<UCatJumpComponent>(TEXT("Jump"));
	SwipeComp = CreateDefaultSubobject<UCatPawSwipeComponent>(TEXT("PawSwipe"));
	CombatComp = CreateDefaultSubobject<UCatCombatComponent>(TEXT("Combat"));
	SocialComp = CreateDefaultSubobject<UCatSocialComponent>(TEXT("Social"));

	Voice = CreateDefaultSubobject<UCatSynthComponent>(TEXT("Voice"));
	Voice->SetupAttachment(RootComponent);
	Voice->SetRelativeLocation(FVector(12.f, 0, 8.f));

	BodyClearance = CreateDefaultSubobject<UCatBodyClearanceComponent>(TEXT("BodyClearance"));
	// strand fur rides the skeletal mesh (the binding skins every hair root to its triangle); assets from the profile
	FurComp = CreateDefaultSubobject<UGroomComponent>(TEXT("Fur"));
	FurComp->SetupAttachment(GetMesh());
	auto MakeBody = [this](const TCHAR* Name)
	{
		USphereComponent* S = CreateDefaultSubobject<USphereComponent>(Name);
		S->SetupAttachment(RootComponent);
		S->InitSphereRadius(6.f);
		S->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		S->SetCollisionObjectType(CatCollision::Body);
		S->SetCollisionResponseToAllChannels(ECR_Ignore);
		S->SetCollisionResponseToChannel(CatCollision::BodyProbe, ECR_Block);
		S->SetGenerateOverlapEvents(false);
		S->SetCanEverAffectNavigation(false);
		S->SetShouldUpdatePhysicsVolume(false);
		S->CanCharacterStepUpOn = ECB_No;
		S->SetHiddenInGame(true);
		return S;
	};
	HeadBody = MakeBody(TEXT("HeadBody"));
	RumpBody = MakeBody(TEXT("RumpBody"));

	AutoPossessAI = EAutoPossessAI::Disabled;
}

void ACatCharacter::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	if (Profile && !bProfileApplied)
	{
		InitializeFromProfile();
	}
}

void ACatCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (!Profile)
	{
		const FString Name = CatClips::CatName(CatId);
		const FString Path = FString::Printf(TEXT("/Game/Characters/Cats/%s/DA_%s.DA_%s"), *Name, *Name, *Name);
		Profile = LoadObject<UCatProfileDataAsset>(nullptr, *Path);
	}
	bProfileApplied = false;
	InitializeFromProfile();
	LastYaw = GetActorRotation().Yaw;
	CurrentArm = ArmIndoor;
	ApplyMovementSpeeds();
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->RegisterCat(this);
	}
}

void ACatCharacter::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->UnregisterCat(this);
	}
	Super::EndPlay(Reason);
}

void ACatCharacter::InitializeFromProfile()
{
	if (!Profile)
	{
		UE_LOG(LogCatSim, Warning, TEXT("%s: no profile asset for %s"), *GetName(), CatClips::CatName(CatId));
		return;
	}
	CatId = Profile->CatId;
	USkeletalMeshComponent* SK = GetMesh();
	if (USkeletalMesh* M = Profile->Mesh.LoadSynchronous())
	{
		if (SK->GetSkeletalMeshAsset() != M)
		{
			SK->SetSkeletalMeshAsset(M);
		}
	}
	RefreshFur();
	SK->SetAnimInstanceClass(UCatAnimInstance::StaticClass());
	if (UCatAnimInstance* A = GetCatAnim())
	{
		A->SetProfile(Profile);
	}
	if (Voice)
	{
		Voice->Configure(Profile->VoicePitchHz, Profile->VoiceBrightness, Profile->PurrDepth);
	}
	FixMeshOrientation();
	bProfileApplied = true;
}

UCatAnimInstance* ACatCharacter::GetCatAnim() const
{
	return GetMesh() ? Cast<UCatAnimInstance>(GetMesh()->GetAnimInstance()) : nullptr;
}

void ACatCharacter::RefreshFur()
{
	if (FurComp && Profile)
	{
		// Strand fur is for the path tracer only: in the real-time modes it cost ~33 ms a frame on a close-up and its
		// sampled lighting was grainy in motion; there the mesh's own shell layers (tools/cats/shells.py) are the fur.
		const UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this);
		const bool bStrands = G && G->GetMode() == ECatRenderMode::PathTracer;
		UGroomAsset* Fur = bStrands ? Profile->Fur.LoadSynchronous() : nullptr;
		UGroomBindingAsset* Binding = Fur ? Profile->FurBinding.LoadSynchronous() : nullptr;
		if (Fur && !Binding)
		{
			UE_LOG(LogCatSim, Warning, TEXT("%s: fur %s has no binding to the mesh; fur off"), *GetName(), *Fur->GetName());
		}
		if (FurComp->GroomAsset != (Binding ? Fur : nullptr) || FurComp->BindingAsset != Binding)
		{
			FurComp->SetGroomAsset(Binding ? Fur : nullptr, Binding);
		}
	}
	// the mesh in Lumen's GI scene (and so in its ray-traced reflections) unless cat.gfx.CatsInLumenGI is 0
	const UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this);
	const bool bIndirect = (G && G->GetMode() == ECatRenderMode::PathTracer) || CVarCatsInLumenGI.GetValueOnGameThread() != 0;
	if (GetMesh() && GetMesh()->bAffectDynamicIndirectLighting != bIndirect)
	{
		GetMesh()->SetAffectDynamicIndirectLighting(bIndirect);
	}
}

bool ACatCharacter::WantsFurFilter() const
{
	return Profile && Profile->bShellFur;
}

void ACatCharacter::FixMeshOrientation()
{
	USkeletalMeshComponent* SK = GetMesh();
	USkeletalMesh* M = SK ? SK->GetSkeletalMeshAsset() : nullptr;
	if (!M)
	{
		return;
	}
	const FReferenceSkeleton& Ref = M->GetRefSkeleton();
	auto FindBone = [&Ref](std::initializer_list<const TCHAR*> Names) -> int32
	{
		for (const TCHAR* N : Names)
		{
			for (int32 I = 0; I < Ref.GetNum(); ++I)
			{
				if (Ref.GetBoneName(I).ToString().Equals(N, ESearchCase::IgnoreCase))
				{
					return I;
				}
			}
		}
		return INDEX_NONE;
	};
	auto RefCS = [&Ref](int32 Bone)
	{
		FTransform T = FTransform::Identity;
		while (Bone != INDEX_NONE)
		{
			T = T * Ref.GetRefBonePose()[Bone];
			Bone = Ref.GetParentIndex(Bone);
		}
		return T.GetLocation();
	};
	const int32 Head = FindBone({ TEXT("Head"), TEXT("head") });
	const int32 Pelvis = FindBone({ TEXT("Pelvis"), TEXT("pelvis"), TEXT("Hips") });
	if (Head != INDEX_NONE && Pelvis != INDEX_NONE)
	{
		const FVector D = (RefCS(Head) - RefCS(Pelvis)).GetSafeNormal2D();
		if (!D.IsNearlyZero())
		{
			MeshYawOffset = -FMath::RadiansToDegrees(FMath::Atan2(D.Y, D.X));
		}
	}
	const FBoxSphereBounds B = M->GetImportedBounds();
	const float MinZ = B.Origin.Z - B.BoxExtent.Z;
	const float Half = GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	SK->SetRelativeLocationAndRotation(FVector(0.f, 0.f, -Half - MinZ), FRotator(0.f, MeshYawOffset, 0.f));
	BaseTranslationOffset = SK->GetRelativeLocation();
	BaseRotationOffset = SK->GetRelativeRotation().Quaternion();
	if (BodyClearance)
	{
		BodyClearance->MeasureBody(M, SK->GetRelativeTransform(), GetDefault<ACatCharacter>()->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight());
	}
}

float ACatCharacter::CameraClearanceAt(const FVector& P) const
{
	const UCapsuleComponent* Cap = GetCapsuleComponent();
	const float R = Cap->GetScaledCapsuleRadius();
	const float H = Cap->GetScaledCapsuleHalfHeight();
	const FVector A = Cap->GetComponentLocation();
	const FVector Up(0.f, 0.f, FMath::Max(0.f, H - R));
	float D = FMath::PointDistToSegment(P, A - Up, A + Up) - R;
	if (BodyClearance)
	{
		FCatBodySphere Head, Rump;
		BodyClearance->GetBodySpheres(Head, Rump);
		D = FMath::Min(D, FMath::PointDistToSegment(P, Head.Start, Head.End) - Head.Radius);
		D = FMath::Min(D, FMath::PointDistToSegment(P, Rump.Start, Rump.End) - Rump.Radius);
		// the ears, over the head's front end
		const float FeetZ = (float)A.Z - H;
		const FVector Ears(Head.End.X, Head.End.Y, FeetZ + BodyClearance->GetEarTop() - 4.f);
		D = FMath::Min(D, (float)FVector::Dist(P, Ears) - 5.f);
	}
	return D - 2.f; // fur
}

float ACatCharacter::MeasureForwardAlignment() const
{
	const USkeletalMeshComponent* SK = GetMesh();
	if (!SK || !SK->GetSkeletalMeshAsset())
	{
		return -2.f;
	}
	const int32 H = SK->GetBoneIndex(TEXT("Head"));
	const int32 P = SK->GetBoneIndex(TEXT("Pelvis"));
	if (H == INDEX_NONE || P == INDEX_NONE)
	{
		return -2.f;
	}
	const FVector D = (SK->GetBoneLocation(TEXT("Head")) - SK->GetBoneLocation(TEXT("Pelvis"))).GetSafeNormal2D();
	return FVector::DotProduct(D, GetActorForwardVector().GetSafeNormal2D());
}

bool ACatCharacter::IsPlayerCat() const
{
	return Controller && Controller->IsPlayerController();
}

void ACatCharacter::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	JumpComp->CancelCharge();
	bSelectionStaged = false;
	ApplyMovementSpeeds();
}

void ACatCharacter::ApplyMovementSpeeds()
{
	UCharacterMovementComponent* Move = GetCharacterMovement();
	float S = bWalking ? WalkSpeed : (bSprinting ? SprintSpeed : TrotSpeed);
	if (CombatComp)
	{
		S *= CombatComp->GetSpeedScale();
	}
	Move->MaxWalkSpeed = S;
	Move->MaxWalkSpeedCrouched = StalkSpeed;
}

void ACatCharacter::SetSprinting(bool bSprint)
{
	bSprinting = bSprint;
	ApplyMovementSpeeds();
}

void ACatCharacter::SetWalking(bool bWalk)
{
	bWalking = bWalk;
	ApplyMovementSpeeds();
}

void ACatCharacter::ToggleCrouch()
{
	if (bIsCrouched)
	{
		UnCrouch();
	}
	else
	{
		if (Posture != ECatPosture::Locomotion && Posture != ECatPosture::Crouch)
		{
			ReturnToLocomotion(0.15f);
		}
		BeginCrouchShrink();
	}
}

void ACatCharacter::BeginCrouchShrink()
{
	UCapsuleComponent* Cap = GetCapsuleComponent();
	if (!bIsCrouched && Cap->GetUnscaledCapsuleRadius() > CrouchRadius)
	{
		Cap->SetCapsuleRadius(CrouchRadius, false);
	}
	Crouch();
}

void ACatCharacter::SetCrouchHeld(bool bHeld)
{
	bCrouchHeld = bHeld;
	if (bHeld) { BeginCrouchShrink(); } else { UnCrouch(); }
}

void ACatCharacter::OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnStartCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
	Posture = ECatPosture::Crouch;
	// The capsule just shrank and its centre (the camera arm's pivot) dropped by ScaledHalfHeightAdjust. Raise the arm
	// by the same amount so the view does not drop with it (UpdateCamera lowers it only under beds and tables), and use
	// a smaller probe: a 9 cm probe at the crouched centre, 5.5 cm up, starts inside the floor and collapses the arm.
	CameraPivotZ += ScaledHalfHeightAdjust;
	CameraArm->SetRelativeLocation(FVector(0.f, 0.f, CameraPivotZ));
	CameraArm->ProbeSize = CrouchProbeSize;
	CameraArm->SocketOffset.Z = 19.f; // a slight dip, so the crouch reads without the view moving much
}

void ACatCharacter::OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnEndCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
	// Widening the capsule straight back to the standing radius was unchecked (the engine tests the stand-up height with
	// the narrow crouch radius), so a cat that stood up against a pane could be pushed out on its far side. BodyClearance
	// widens it this frame, once there is room.
	if (!CatCollision::FixesEnabled())
	{
		GetCapsuleComponent()->SetCapsuleRadius(StandRadius, true);
	}
	// the centre rose back up: take the compensation out at once so the pivot stays put in the world
	CameraPivotZ = FMath::Max(0.f, CameraPivotZ - ScaledHalfHeightAdjust);
	CameraArm->SetRelativeLocation(FVector(0.f, 0.f, CameraPivotZ));
	CameraArm->ProbeSize = StandProbeSize;
	CameraArm->SocketOffset.Z = 24.f;
	if (Posture == ECatPosture::Crouch)
	{
		Posture = ECatPosture::Locomotion;
	}
}

bool ACatCharacter::PressJump()
{
	if (bMovementLocked)
	{
		return false;
	}
	if (SocialComp && SocialComp->IsBusy())
	{
		SocialComp->CancelSocial();
	}
	if (CombatComp && CombatComp->IsInFight())
	{
		return CombatComp->HandleJumpInput(GetCharacterMovement()->GetCurrentAcceleration());
	}
	if (Posture != ECatPosture::Locomotion && Posture != ECatPosture::Crouch)
	{
		ReturnToLocomotion(0.1f);
	}
	return JumpComp->BeginCharge();
}

bool ACatCharacter::ReleaseJump()
{
	if (bMovementLocked || (CombatComp && CombatComp->IsInFight()))
	{
		JumpComp->CancelCharge();
		return false;
	}
	return JumpComp->ReleaseCharge();
}

bool ACatCharacter::RequestSwipe()
{
	if (bMovementLocked && !(CombatComp && CombatComp->IsInFight()))
	{
		return false;
	}
	if (IsDancing())
	{
		StopDance();
	}
	// Shift + LMB in a brawl = charged pounce into a tornado tussle
	if (CombatComp && CombatComp->IsInFight() && bSprinting && CombatComp->TryPounce())
	{
		return true;
	}
	return SwipeComp->RequestSwipe();
}

bool ACatCharacter::RequestSocial()
{
	if (SocialComp->IsBusy())
	{
		SocialComp->CancelSocial();
		return true;
	}
	if (CombatComp && CombatComp->IsInFight())
	{
		return false;
	}
	return SocialComp->TryInteract();
}

void ACatCharacter::CycleDance()
{
	if (CombatComp && CombatComp->IsInFight())
	{
		return;
	}
	DanceCycleIndex = (DanceCycleIndex + 1) % 3;
	StartDance(CatClips::DanceForIndex(DanceCycleIndex), 0.f);
}

void ACatCharacter::StartDance(ECatClip Clip, float Duration)
{
	if (bIsCrouched)
	{
		UnCrouch();
	}
	DanceClip = Clip;
	DanceTimeLeft = Duration;
	SetPosture(ECatPosture::Dance, Clip, 0.18f);
	GetCharacterMovement()->StopMovementImmediately();
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->NotifyDance(this, Clip, true);
	}
}

void ACatCharacter::StopDance()
{
	if (!IsDancing())
	{
		return;
	}
	DanceClip = ECatClip::MAX;
	DanceTimeLeft = 0.f;
	ReturnToLocomotion(0.25f);
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->NotifyDance(this, ECatClip::MAX, false);
	}
}

void ACatCharacter::SetPosture(ECatPosture NewPosture, ECatClip Clip, float Blend)
{
	Posture = NewPosture;
	UCatAnimInstance* A = GetCatAnim();
	if (!A)
	{
		return;
	}
	ECatClip C = Clip;
	switch (NewPosture)
	{
	case ECatPosture::Sit: if (C == ECatClip::MAX) C = ECatClip::Idle_Sit; break;
	case ECatPosture::Loaf: if (C == ECatClip::MAX) C = ECatClip::Idle_Loaf; break;
	case ECatPosture::Cuddle: if (C == ECatClip::MAX) C = ECatClip::Cuddle_Curl_Together; break;
	case ECatPosture::FightStance: if (C == ECatClip::MAX) C = ECatClip::Fight_Arch_Hiss; break;
	case ECatPosture::Knockdown: if (C == ECatClip::MAX) C = ECatClip::Fight_Tumble_Knockdown; break;
	case ECatPosture::Dance: if (C == ECatClip::MAX) C = CatClips::SignatureDance(CatId); break;
	default: break;
	}
	if (C == ECatClip::MAX)
	{
		A->PlayLocomotion(Blend);
	}
	else
	{
		A->PlayBase(C, Blend, 1.f, NewPosture == ECatPosture::Dance || NewPosture == ECatPosture::Knockdown);
	}
}

void ACatCharacter::ReturnToLocomotion(float Blend)
{
	if (Posture == ECatPosture::Dance)
	{
		DanceClip = ECatClip::MAX;
	}
	Posture = bIsCrouched ? ECatPosture::Crouch : ECatPosture::Locomotion;
	if (UCatAnimInstance* A = GetCatAnim())
	{
		A->PlayLocomotion(Blend);
	}
	IdleTimer = 0.f;
}

float ACatCharacter::PlayAction(ECatClip Clip, float Rate, float BlendIn, float BlendOut)
{
	UCatAnimInstance* A = GetCatAnim();
	return A ? A->PlayAction(Clip, BlendIn, BlendOut, Rate) : 0.f;
}

float ACatCharacter::PlayUpperBody(ECatClip Clip, float Rate)
{
	UCatAnimInstance* A = GetCatAnim();
	return A ? A->PlayUpperBody(Clip, Rate) : 0.f;
}

void ACatCharacter::PlayVoice(ECatVoice V, float Intensity)
{
	if (Voice)
	{
		Voice->TriggerVoice(V, Intensity);
	}
	if (V == ECatVoice::Hiss || V == ECatVoice::Yowl || V == ECatVoice::Meow || V == ECatVoice::Chirp)
	{
		if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
		{
			Ev->NotifyNoise(this, GetActorLocation(), V == ECatVoice::Yowl ? 1.f : 0.5f);
		}
	}
}

void ACatCharacter::SetPurring(float Intensity)
{
	if (Voice)
	{
		Voice->SetPurr(Intensity);
	}
}

void ACatCharacter::StageForSelection()
{
	bSelectionStaged = true;
	bMovementLocked = true;
	GetCharacterMovement()->StopMovementImmediately();
	if (bIsCrouched)
	{
		UnCrouch();
	}
	SetActorTransform(SelectionTransform, false, nullptr, ETeleportType::TeleportPhysics);
	SetPosture(ECatPosture::Sit, ECatClip::Idle_Sit, 0.1f);
}

void ACatCharacter::LeaveSelectionStage()
{
	bSelectionStaged = false;
	bMovementLocked = false;
	DanceClip = ECatClip::MAX;
	ReturnToLocomotion(0.3f);
}

void ACatCharacter::SetSelectionFocused(bool bFocused)
{
	if (bFocused)
	{
		DanceClip = CatClips::SignatureDance(CatId);
		SetPosture(ECatPosture::Dance, DanceClip, 0.18f);
	}
	else
	{
		DanceClip = ECatClip::MAX;
		SetPosture(ECatPosture::Sit, ECatClip::Idle_Sit, 0.25f);
	}
}

void ACatCharacter::FaceLocation(const FVector& Location)
{
	const FVector D = (Location - GetActorLocation()).GetSafeNormal2D();
	if (!D.IsNearlyZero())
	{
		SetActorRotation(FRotator(0.f, D.Rotation().Yaw, 0.f));
	}
}

const FLinearColor& ACatCharacter::GetCoatColorA() const
{
	static const FLinearColor Fallback(0.85f, 0.55f, 0.25f);
	return Profile ? Profile->CoatColorA : Fallback;
}

const FLinearColor& ACatCharacter::GetCoatColorB() const
{
	static const FLinearColor Fallback(1.f, 1.f, 1.f);
	return Profile ? Profile->CoatColorB : Fallback;
}

ECatSurface ACatCharacter::GetSurfaceUnderPaws() const
{
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatSurface), true, this);
	Q.bReturnPhysicalMaterial = true;
	const FVector S = GetActorLocation();
	if (!GetWorld()->LineTraceSingleByChannel(Hit, S, S - FVector(0, 0, 60.f), ECC_Visibility, Q))
	{
		return ECatSurface::Default;
	}
	if (const UPhysicalMaterial* PM = Hit.PhysMaterial.Get())
	{
		const FString N = PM->GetName();
		if (N.Contains(TEXT("Wood"))) return ECatSurface::WoodLVP;
		if (N.Contains(TEXT("Tile"))) return ECatSurface::Tile;
		if (N.Contains(TEXT("Quartz"))) return ECatSurface::Quartz;
		if (N.Contains(TEXT("Rug"))) return ECatSurface::RugPlush;
		if (N.Contains(TEXT("Grass")) || N.Contains(TEXT("Lawn"))) return ECatSurface::LawnGrass;
		if (N.Contains(TEXT("Concrete"))) return ECatSurface::Concrete;
		if (N.Contains(TEXT("Fabric"))) return ECatSurface::Fabric;
		if (N.Contains(TEXT("Metal"))) return ECatSurface::Metal;
	}
	const FString HitOwner = Hit.GetActor() ? Hit.GetActor()->GetName() : FString();
	const FString Comp = Hit.GetComponent() ? Hit.GetComponent()->GetName() : FString();
	if (HitOwner.Contains(TEXT("Lawn")) || Comp.Contains(TEXT("Lawn")) || Comp.Contains(TEXT("Grass")))
	{
		return ECatSurface::LawnGrass;
	}
	return bIndoors ? ECatSurface::WoodLVP : ECatSurface::Concrete;
}

bool ACatCharacter::HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection)
{
	if (!Swiper || Swiper == this || !CombatComp)
	{
		return false;
	}
	CombatComp->ReceiveSwipe(Swiper, SwipeDirection);
	return true;
}

void ACatCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);
	const float Drop = FallStartZ - GetActorLocation().Z;
	JumpComp->NotifyLanded(Hit);
	if (Posture == ECatPosture::Knockdown)
	{
		return;
	}
	if (Drop > 30.f || GetVelocity().Z < -350.f)
	{
		const float Rate = FMath::GetMappedRangeValueClamped(FVector2f(30.f, 200.f), FVector2f(1.6f, 1.1f), Drop);
		PlayAction(ECatClip::Jump_Land_Absorb, Rate, 0.04f, 0.14f);
	}
	if (Voice)
	{
		Voice->TriggerFootstep(GetSurfaceUnderPaws(), FMath::Clamp(Drop / 150.f, 0.35f, 1.f));
	}
	// zero fall damage by design: cats always land on their feet.
}

void ACatCharacter::BeginAuditPose(ECatClip Clip, float Time)
{
	bAuditPose = true;
	LastYaw = GetActorRotation().Yaw;
	if (UCharacterMovementComponent* Move = GetCharacterMovement())
	{
		Move->StopMovementImmediately();
		Move->DisableMovement();
	}
	if (UCatAnimInstance* A = GetCatAnim())
	{
		A->StopAction(0.f);
		A->PlayBase(Clip, 0.f, 0.f, true);
		A->SetBaseTime(Time);
	}
}

void ACatCharacter::EndAuditPose()
{
	if (!bAuditPose)
	{
		return;
	}
	bAuditPose = false;
	if (UCharacterMovementComponent* Move = GetCharacterMovement())
	{
		Move->SetMovementMode(MOVE_Falling);
	}
	ReturnToLocomotion(0.1f);
}

void ACatCharacter::UpdateAnimInputs(float Dt)
{
	UCatAnimInstance* A = GetCatAnim();
	if (!A)
	{
		return;
	}
	if (bAuditPose)
	{
		A->Speed = 0.f;
		A->bCrouching = false;
		A->bFalling = false;
		A->VerticalSpeed = 0.f;
		A->YawRateDegPerSec = 0.f;
		A->bHasLookAt = false;
		A->bEnableIK = false;
		return;
	}
	const UCharacterMovementComponent* Move = GetCharacterMovement();
	A->Speed = Move->IsMovingOnGround() ? GetVelocity().Size2D() : 0.f;
	A->bCrouching = bIsCrouched;
	A->bFalling = Move->IsFalling() && !JumpComp->IsMantling();
	A->VerticalSpeed = GetVelocity().Z;
	const float Yaw = GetActorRotation().Yaw;
	A->YawRateDegPerSec = Dt > 0.f ? FMath::FindDeltaAngleDegrees(LastYaw, Yaw) / Dt : 0.f;
	LastYaw = Yaw;
	A->LookAtTarget = LookAtTarget;
	A->bHasLookAt = bHasLookAt;
	A->bEnableIK = Move->IsMovingOnGround() && Posture != ECatPosture::Dance && Posture != ECatPosture::Knockdown && !JumpComp->IsMantling();
}

void ACatCharacter::UpdateCamera(float Dt)
{
	if (!IsPlayerCat())
	{
		return;
	}
	const bool bFight = CombatComp && CombatComp->IsInFight();
	const float Target = (bIndoors ? ArmIndoor : ArmOutdoor) + (bFight ? ArmFightExtra : 0.f);
	CurrentArm = FMath::FInterpTo(CurrentArm, Target, Dt, 2.5f);
	CameraArm->TargetArmLength = CurrentArm;
	// Crouched: keep the pivot at standing height, but under a bed or table lower it so the probe fits below the
	// underside (otherwise the arm starts inside the bed frame and collapses onto the cat).
	float PivotTarget = 0.f;
	if (bIsCrouched)
	{
		const float Full = GetCharacterMovement()->GetCrouchedHalfHeight() > 0.f
			? GetDefaultHalfHeight() - GetCharacterMovement()->GetCrouchedHalfHeight() : 0.f;
		PivotTarget = Full;
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(CatCamPivot), false, this);
		const FVector C = GetActorLocation();
		if (GetWorld()->SweepSingleByChannel(Hit, C, C + FVector(0.f, 0.f, Full + CrouchProbeSize + 2.f), FQuat::Identity, ECC_Camera,
			FCollisionShape::MakeSphere(CrouchProbeSize * 0.5f), Q))
		{
			PivotTarget = FMath::Clamp(Hit.Distance - CrouchProbeSize * 0.5f - 1.f, 0.f, Full);
		}
	}
	CameraPivotZ = FMath::FInterpTo(CameraPivotZ, PivotTarget, Dt, 10.f);
	CameraArm->SetRelativeLocation(FVector(0.f, 0.f, CameraPivotZ));
	const bool bGallop = bSprinting && GetVelocity().Size2D() > 400.f;
	const float FOV = BaseFOV + (bGallop ? SprintFOVBoost : 0.f);
	FollowCamera->SetFieldOfView(FMath::FInterpTo(FollowCamera->FieldOfView, FOV, Dt, 4.f));
}

void ACatCharacter::UpdateFootsteps(float Dt)
{
	const UCharacterMovementComponent* Move = GetCharacterMovement();
	if (!Move->IsMovingOnGround() || !Voice)
	{
		StrideAccum = 0.f;
		return;
	}
	const float V = GetVelocity().Size2D();
	if (V < 15.f)
	{
		return;
	}
	StrideAccum += V * Dt;
	const float Interval = FMath::GetMappedRangeValueClamped(FVector2f(60.f, 560.f), FVector2f(16.f, 52.f), V);
	if (StrideAccum >= Interval)
	{
		StrideAccum -= Interval;
		Voice->TriggerFootstep(GetSurfaceUnderPaws(), FMath::GetMappedRangeValueClamped(FVector2f(60.f, 560.f), FVector2f(0.15f, 0.6f), V));
	}
}

void ACatCharacter::Tick(float Dt)
{
	Super::Tick(Dt);
	const UCharacterMovementComponent* Move = GetCharacterMovement();

	IndoorCheckTimer -= Dt;
	if (IndoorCheckTimer <= 0.f)
	{
		IndoorCheckTimer = 0.25f;
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(CatIndoor), false, this);
		const FVector S = GetActorLocation() + FVector(0, 0, 20.f);
		bIndoors = GetWorld()->LineTraceSingleByChannel(Hit, S, S + FVector(0, 0, 900.f), ECC_Visibility, Q);
	}

	if (!Move->IsFalling())
	{
		FallStartZ = GetActorLocation().Z;
	}
	else
	{
		FallStartZ = FMath::Max(FallStartZ, GetActorLocation().Z);
	}

	const bool bHasInput = Move->GetCurrentAcceleration().SizeSquared() > 1.f;
	if (bAuditPose)
	{
		UpdateAnimInputs(Dt);
		return;
	}
	if (!bSelectionStaged)
	{
		if (Posture == ECatPosture::Dance)
		{
			if (DanceTimeLeft > 0.f)
			{
				DanceTimeLeft -= Dt;
				if (DanceTimeLeft <= 0.f)
				{
					StopDance();
				}
			}
			if (bHasInput && IsPlayerCat())
			{
				StopDance();
			}
		}
		else if ((Posture == ECatPosture::Sit || Posture == ECatPosture::Loaf) && bHasInput)
		{
			ReturnToLocomotion(0.2f);
		}

		// Player idle behaviour: settle into a sit, then a loaf.
		if (IsPlayerCat() && Posture == ECatPosture::Locomotion && !bHasInput && Move->IsMovingOnGround() && GetVelocity().SizeSquared() < 4.f
			&& !(CombatComp && CombatComp->IsInFight()))
		{
			IdleTimer += Dt;
			if (IdleTimer > 9.f)
			{
				SetPosture(ECatPosture::Sit, ECatClip::Idle_Sit, 0.4f);
			}
		}
		else if (IsPlayerCat() && Posture == ECatPosture::Sit && !bHasInput)
		{
			IdleTimer += Dt;
			if (IdleTimer > 24.f)
			{
				SetPosture(ECatPosture::Loaf, ECatClip::Idle_Loaf, 0.6f);
			}
		}
		else if (Posture != ECatPosture::Sit && Posture != ECatPosture::Loaf)
		{
			IdleTimer = 0.f;
		}
	}

	ApplyMovementSpeeds();
	UpdateAnimInputs(Dt);
	UpdateCamera(Dt);
	UpdateFootsteps(Dt);
}
