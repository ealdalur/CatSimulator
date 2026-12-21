#include "InteractableDoor.h"
#include "Engine/StaticMesh.h"
#include "CatCharacter.h"
#include "CatAudioSubsystem.h"
#include "CatEventSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"

AInteractableDoor::AInteractableDoor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	USceneComponent* Pivot = CreateDefaultSubobject<USceneComponent>(TEXT("Pivot"));
	Pivot->SetMobility(EComponentMobility::Movable);
	RootComponent = Pivot;
	Leaf = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Leaf"));
	Leaf->SetupAttachment(Pivot);
	Leaf->SetMobility(EComponentMobility::Movable);
	Leaf->SetCollisionProfileName(UCollisionProfile::BlockAllDynamic_ProfileName);
	Leaf->SetCanEverAffectNavigation(true);
	Leaf->bFillCollisionUnderneathForNavmesh = false;
	Leaf->SetGenerateOverlapEvents(false);
	LeafGlass = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("LeafGlass"));
	LeafGlass->SetupAttachment(Leaf);
	LeafGlass->SetMobility(EComponentMobility::Movable);
	LeafGlass->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	LeafGlass->SetCanEverAffectNavigation(false);
	LeafGlass->SetGenerateOverlapEvents(false);
	LeafGlass->SetCastShadow(false);
}

void AInteractableDoor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	ClosedTransform = Transform;
	if (DoorType == ECatDoorType::Hinged)
	{
		ClosedTransform.SetRotation(FRotator(0.f, ClosedYaw, 0.f).Quaternion());
	}
	Current = Target = Start = InitialOpen;
	ApplyPose(Current);
}

void AInteractableDoor::BeginPlay()
{
	Super::BeginPlay();
	ClosedTransform = GetActorTransform();
	if (DoorType == ECatDoorType::Hinged)
	{
		ClosedTransform.SetRotation(FRotator(0.f, ClosedYaw, 0.f).Quaternion());
	}
	else if (DoorType == ECatDoorType::Sliding)
	{
		// actor was placed at the closed origin; current pose may be the initial fraction
		ClosedTransform.SetLocation(GetActorLocation() - SlideDirection.GetSafeNormal() * SlideTravel * InitialOpen);
	}
	else
	{
		// pick the hinge-rotation sense that swings the bottom edge inward
		const FVector Bottom = FQuat(FVector::XAxisVector, FMath::DegreesToRadians(30.f)).RotateVector(FVector(0, 0, -1));
		const FVector BottomWorld = ClosedTransform.GetRotation().RotateVector(Bottom);
		OverheadSign = FVector::DotProduct(BottomWorld, OverheadInward) > 0.f ? 1.f : -1.f;
	}
	Current = Target = Start = InitialOpen;
	ApplyPose(Current);
}

void AInteractableDoor::ApplyPose(float Value)
{
	switch (DoorType)
	{
	case ECatDoorType::Hinged:
		SetActorLocationAndRotation(ClosedTransform.GetLocation(), FRotator(0.f, ClosedYaw + Value, 0.f));
		break;
	case ECatDoorType::Sliding:
		SetActorLocation(ClosedTransform.GetLocation() + SlideDirection.GetSafeNormal() * SlideTravel * Value);
		break;
	case ECatDoorType::Overhead:
	{
		const FQuat Q = ClosedTransform.GetRotation() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(Value * OverheadSign));
		SetActorLocationAndRotation(ClosedTransform.GetLocation(), Q);
		break;
	}
	}
}

void AInteractableDoor::StartMove(float NewTarget)
{
	if (FMath::IsNearlyEqual(NewTarget, Target) && !bMoving && FMath::IsNearlyEqual(Current, Target))
	{
		return;
	}
	Start = Current;
	Target = NewTarget;
	MoveT = 0.f;
	const float Span = DoorType == ECatDoorType::Sliding ? 1.f : FMath::Max(1.f, OpenAngleMax);
	const float Frac = FMath::Clamp(FMath::Abs(Target - Start) / Span, 0.2f, 1.f);
	const float Base = DoorType == ECatDoorType::Overhead ? 3.4f : (DoorType == ECatDoorType::Sliding ? 0.7f : OpenDuration);
	MoveDuration = Base * (DoorType == ECatDoorType::Hinged ? 1.f : FMath::Sqrt(Frac));
	bMoving = true;
	SetActorTickEnabled(true);
	NumToggles++;
	// Out of the navmesh while it swings, back in once at the final pose: one tile rebuild per move instead of one
	// per frame of motion (the AI sees the doorway as passable for the half second it moves).
	Leaf->SetCanEverAffectNavigation(false);
	if (UCatAudioSubsystem* A = UCatAudioSubsystem::Get(this))
	{
		const FVector At = Leaf->Bounds.Origin;
		switch (DoorType)
		{
		case ECatDoorType::Hinged:
			if (FMath::IsNearlyZero(Start, 2.f))
			{
				A->PlayFoley(At, ECatFoley::DoorLatch, 0.7f);
			}
			if (FMath::FRand() < 0.65f)
			{
				A->PlayFoley(At, ECatFoley::DoorCreak, FMath::FRandRange(0.4f, 0.8f), MoveDuration * 0.9f);
			}
			break;
		case ECatDoorType::Sliding:
			A->PlayFoley(At, ECatFoley::SlideRumble, 0.7f, MoveDuration);
			break;
		case ECatDoorType::Overhead:
			A->PlayFoley(At, ECatFoley::GarageMotor, 0.9f, MoveDuration);
			break;
		}
	}
}

void AInteractableDoor::Open(const FVector& AwayFrom)
{
	switch (DoorType)
	{
	case ECatDoorType::Hinged:
	{
		float Sign = (float)PreferredOpenSign;
		if (Sign == 0.f)
		{
			// A +yaw swing moves a leaf point at hinge-local (x, y) along (-y, x). The leaf may extend either
			// way from its hinge (left / right leaf of a double door), so use the leaf's own centre.
			const UStaticMesh* LeafMesh = Leaf->GetStaticMesh();
			const FVector LocalCentre = Leaf->GetRelativeTransform().TransformPosition(LeafMesh ? LeafMesh->GetBounds().Origin : FVector(1.f, 0.f, 0.f));
			const FRotator ClosedRot(0.f, ClosedYaw, 0.f);
			const FVector SwingDir = ClosedRot.RotateVector(FVector(-LocalCentre.Y, LocalCentre.X, 0.f)).GetSafeNormal();
			const FVector LeafCentre = ClosedTransform.GetLocation() + ClosedRot.RotateVector(LocalCentre);
			const float Side = FVector::DotProduct(AwayFrom - LeafCentre, SwingDir);
			Sign = Side > 0.f ? -1.f : 1.f;
		}
		StartMove(Sign * OpenAngleMax);
		break;
	}
	case ECatDoorType::Sliding:
		StartMove(1.f);
		break;
	case ECatDoorType::Overhead:
		StartMove(OpenAngleMax);
		break;
	}
}

void AInteractableDoor::Close()
{
	StartMove(0.f);
}

void AInteractableDoor::Toggle(const FVector& InstigatorLocation)
{
	const bool bOpenNow = DoorType == ECatDoorType::Sliding ? Current > 0.05f : FMath::Abs(Current) > 4.f;
	const bool bHeadingOpen = bMoving ? FMath::Abs(Target) > 0.01f : bOpenNow;
	if (bHeadingOpen)
	{
		Close();
	}
	else
	{
		Open(InstigatorLocation);
	}
}

void AInteractableDoor::ResetToInitial()
{
	const bool bChanged = bMoving || !FMath::IsNearlyEqual(Current, InitialOpen);
	bMoving = false;
	Current = Target = Start = InitialOpen;
	MoveT = 0.f;
	SetActorTickEnabled(false);
	if (bChanged)
	{
		ApplyPose(Current);
	}
	Leaf->SetCanEverAffectNavigation(true);
}

bool AInteractableDoor::HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection)
{
	Toggle(Swiper ? Swiper->GetActorLocation() : PawLocation - SwipeDirection * 50.f);
	return true;
}

void AInteractableDoor::Tick(float Dt)
{
	Super::Tick(Dt);
	if (!bMoving)
	{
		SetActorTickEnabled(false);
		return;
	}
	MoveT += Dt / FMath::Max(0.05f, MoveDuration);
	const float A = FMath::Clamp(MoveT, 0.f, 1.f);
	// ease-out swing with a tiny settle; sliding/overhead use smooth ease-in-out
	const float E = DoorType == ECatDoorType::Hinged ? 1.f - FMath::Pow(1.f - A, 3.f) : FMath::InterpEaseInOut(0.f, 1.f, A, 2.f);
	Current = FMath::Lerp(Start, Target, E);
	ApplyPose(Current);
	if (A >= 1.f)
	{
		bMoving = false;
		Current = Target;
		Leaf->SetCanEverAffectNavigation(true);
		if (FMath::IsNearlyZero(Target) && DoorType != ECatDoorType::Sliding)
		{
			if (UCatAudioSubsystem* Au = UCatAudioSubsystem::Get(this))
			{
				Au->PlayFoley(Leaf->Bounds.Origin, ECatFoley::DoorThud, DoorType == ECatDoorType::Overhead ? 1.f : 0.6f);
			}
		}
	}
}
