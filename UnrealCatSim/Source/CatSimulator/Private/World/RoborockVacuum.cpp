#include "RoborockVacuum.h"
#include "CatCharacter.h"
#include "CatEventSubsystem.h"
#include "CatAudioSubsystem.h"
#include "CatFxSynthComponents.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

#define LOCTEXT_NAMESPACE "Roborock"

namespace
{
	constexpr float BodyRadius = 17.5f;
	constexpr float BodyHalfHeight = 4.75f;
}

ARoborockVacuum::ARoborockVacuum()
{
	PrimaryActorTick.bCanEverTick = true;
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cyl(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));

	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	RootComponent = Body;
	Body->SetMobility(EComponentMobility::Movable);
	Body->SetWorldScale3D(FVector(BodyRadius * 2.f / 100.f, BodyRadius * 2.f / 100.f, BodyHalfHeight * 2.f / 100.f));
	Body->SetCollisionProfileName(UCollisionProfile::BlockAllDynamic_ProfileName);
	Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Body->CanCharacterStepUpOn = ECB_Yes;
	Body->SetCanEverAffectNavigation(false);

	Lidar = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Lidar"));
	Lidar->SetupAttachment(Body);
	Lidar->SetRelativeLocation(FVector(-12.f, 0.f, 62.f)); // in body-relative (scaled) space
	Lidar->SetRelativeScale3D(FVector(0.26f, 0.26f, 0.3f));
	Lidar->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	Bumper = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Bumper"));
	Bumper->SetupAttachment(Body);
	Bumper->SetRelativeLocation(FVector(4.f, 0.f, -8.f));
	Bumper->SetRelativeScale3D(FVector(0.96f, 0.98f, 0.7f));
	Bumper->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	if (Cyl.Succeeded())
	{
		Body->SetStaticMesh(Cyl.Object);
		Lidar->SetStaticMesh(Cyl.Object);
		Bumper->SetStaticMesh(Cyl.Object);
	}
	Motor = CreateDefaultSubobject<UCatImpactSynthComponent>(TEXT("Motor"));
	Motor->SetupAttachment(Body);
}

void ARoborockVacuum::BeginPlay()
{
	Super::BeginPlay();
	if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		auto Make = [this, Base](const FLinearColor& C)
		{
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, this);
			M->SetVectorParameterValue(TEXT("Color"), C);
			return M;
		};
		Body->SetMaterial(0, Make(FLinearColor(0.85f, 0.86f, 0.88f)));
		Lidar->SetMaterial(0, Make(FLinearColor(0.03f, 0.03f, 0.035f)));
		Bumper->SetMaterial(0, Make(FLinearColor(0.02f, 0.02f, 0.02f)));
	}
	DockLocation = GetActorLocation();
	DockRotation = GetActorRotation();
}

bool ARoborockVacuum::HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection)
{
	if (State == ERoborockState::Cleaning)
	{
		ReturnToDock();
	}
	else
	{
		StartCleaning();
	}
	return true;
}

void ARoborockVacuum::StartCleaning()
{
	State = ERoborockState::Cleaning;
	RunTime = 0.f;
	Motor->SetHum(0.7f, 1.f);
	if (UCatAudioSubsystem* A = UCatAudioSubsystem::Get(this))
	{
		A->PlayFoley(GetActorLocation(), ECatFoley::Ding, 0.4f);
	}
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->Toast(LOCTEXT("Start", "The Roborock whirs to life. Hop on!"), 2.5f);
	}
}

void ARoborockVacuum::ResetToDock()
{
	State = ERoborockState::Docked;
	RunTime = 0.f;
	TurnRemaining = 0.f;
	WanderPhase = 0.f;
	Rider.Reset();
	Motor->SetHum(0.f, 1.f);
	SetActorLocationAndRotation(DockLocation, DockRotation, false, nullptr, ETeleportType::TeleportPhysics);
}

void ARoborockVacuum::ReturnToDock()
{
	State = ERoborockState::Returning;
	Motor->SetHum(0.55f, 0.9f);
}

void ARoborockVacuum::Drive(float Dt, float DesiredYaw, bool bHasDesired)
{
	FRotator R = GetActorRotation();
	if (TurnRemaining != 0.f)
	{
		const float Step = FMath::Sign(TurnRemaining) * FMath::Min(FMath::Abs(TurnRemaining), TurnRate * Dt);
		R.Yaw += Step;
		TurnRemaining -= Step;
		SetActorRotation(R);
		return;
	}
	if (bHasDesired)
	{
		const float D = FMath::FindDeltaAngleDegrees(R.Yaw, DesiredYaw);
		R.Yaw += FMath::Clamp(D, -TurnRate * Dt, TurnRate * Dt);
		if (FMath::Abs(D) > 35.f)
		{
			SetActorRotation(R);
			return; // rotate in place first
		}
	}
	else
	{
		WanderPhase += Dt;
		R.Yaw += FMath::Sin(WanderPhase * 0.7f) * 6.f * Dt;
	}
	SetActorRotation(R);

	const FVector Fwd = R.Vector();
	FVector Loc = GetActorLocation();
	// follow the floor (rugs, thresholds)
	FHitResult Floor;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(RoborockFloor), false, this);
	if (Rider.IsValid()) Q.AddIgnoredActor(Rider.Get());
	if (GetWorld()->LineTraceSingleByChannel(Floor, Loc + FVector(0, 0, 6.f), Loc - FVector(0, 0, 30.f), ECC_Visibility, Q))
	{
		Loc.Z = FMath::FInterpTo(Loc.Z, Floor.ImpactPoint.Z + BodyHalfHeight + 0.4f, Dt, 12.f);
	}
	FHitResult Hit;
	const FVector Target = Loc + Fwd * Speed * Dt;
	SetActorLocation(Target, true, &Hit);
	if (Hit.bBlockingHit && Hit.GetActor() != Rider.Get())
	{
		// bump: back off a touch, turn away
		TurnRemaining = (FMath::RandBool() ? 1.f : -1.f) * FMath::FRandRange(100.f, 160.f);
		SetActorLocation(GetActorLocation() - Fwd * 1.5f, false);
		if (UCatAudioSubsystem* A = UCatAudioSubsystem::Get(this))
		{
			A->PlayImpact(Hit.ImpactPoint, ECatImpactMaterial::Plastic, 0.25f, 35.f);
		}
	}
	else
	{
		DistanceTravelled += Speed * Dt;
	}
}

void ARoborockVacuum::DetectRider()
{
	TArray<FOverlapResult> Over;
	const FVector Top = GetActorLocation() + FVector(0, 0, BodyHalfHeight + 12.f);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(RoborockRider), false, this);
	GetWorld()->OverlapMultiByChannel(Over, Top, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(BodyRadius * 0.85f, 10.f), Q);
	ACatCharacter* Found = nullptr;
	for (const FOverlapResult& O : Over)
	{
		if (ACatCharacter* C = Cast<ACatCharacter>(O.GetActor()))
		{
			if (C->GetCharacterMovement()->GetMovementBaseObject() == Body)
			{
				Found = C;
				break;
			}
		}
	}
	if (Found && Found != Rider.Get())
	{
		NumRides++;
		if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
		{
			Ev->Toast(FText::Format(LOCTEXT("Ride", "{0} is riding the Roborock!"), FText::FromString(CatClips::CatDisplayName(Found->CatId))), 2.5f);
		}
		if (State == ERoborockState::Docked)
		{
			StartCleaning();
		}
	}
	if (Found != Rider.Get())
	{
		Body->ClearMoveIgnoreActors();
		if (Found)
		{
			Body->IgnoreActorWhenMoving(Found, true);
		}
	}
	Rider = Found;
}

void ARoborockVacuum::Tick(float Dt)
{
	Super::Tick(Dt);
	RiderCheck -= Dt;
	if (RiderCheck <= 0.f)
	{
		RiderCheck = 0.2f;
		DetectRider();
	}
	switch (State)
	{
	case ERoborockState::Docked:
		Motor->SetHum(0.f);
		return;
	case ERoborockState::Cleaning:
	{
		RunTime += Dt;
		const FVector ToDock = DockLocation - GetActorLocation();
		const bool bTooFar = ToDock.Size2D() > MaxRoam;
		Drive(Dt, ToDock.Rotation().Yaw, bTooFar);
		Lidar->AddLocalRotation(FRotator(0.f, 600.f * Dt, 0.f));
		if (RunTime > RunLength)
		{
			ReturnToDock();
		}
		break;
	}
	case ERoborockState::Returning:
	{
		const FVector ToDock = DockLocation - GetActorLocation();
		if (ToDock.Size2D() < 8.f)
		{
			State = ERoborockState::Docked;
			SetActorRotation(DockRotation);
			Motor->SetHum(0.f);
			return;
		}
		Drive(Dt, ToDock.Rotation().Yaw, true);
		Lidar->AddLocalRotation(FRotator(0.f, 600.f * Dt, 0.f));
		break;
	}
	}
}

#undef LOCTEXT_NAMESPACE
