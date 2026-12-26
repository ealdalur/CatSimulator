#include "SwattableProp.h"
#include "CatCharacter.h"
#include "CatAudioSubsystem.h"
#include "CatEventSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "PhysicsEngine/BodyInstance.h"

#define LOCTEXT_NAMESPACE "CatProp"

int32 ASwattableProp::NumKnockedOffTotal = 0;

ASwattableProp::ASwattableProp()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.25f;
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetCollisionProfileName(TEXT("SwattableProp"));
	Mesh->SetSimulatePhysics(true);
	Mesh->SetNotifyRigidBodyCollision(true);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->BodyInstance.bStartAwake = false;
	Mesh->BodyInstance.bUseCCD = true;
	GlassPart = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("GlassPart"));
	GlassPart->SetupAttachment(Mesh);
	GlassPart->SetMobility(EComponentMobility::Movable);
	// solid: welded into the simulated body (static mesh components auto-weld to a simulating parent), so a lid or a
	// jar no longer lets paws and the floor through its glass
	GlassPart->SetCollisionProfileName(TEXT("SwattableProp"));
	GlassPart->SetCanEverAffectNavigation(false);
	GlassPart->SetGenerateOverlapEvents(false);
	Mesh->BodyInstance.SetUseCCD(true);
	Mesh->SetLinearDamping(0.15f);
	Mesh->SetAngularDamping(0.35f);
	Mesh->bReplicatePhysicsToAutonomousProxy = false;
}

void ASwattableProp::CategoryDefaults(FName C, float& M, ECatImpactMaterial& Mat)
{
	const FString S = C.ToString().ToLower();
	struct FRow { const TCHAR* Cat; float Kg; ECatImpactMaterial Mat; };
	static const FRow Rows[] = {
		// spec 5.4 category masses
		{ TEXT("figurine"), 0.12f, ECatImpactMaterial::Plastic },
		{ TEXT("remote"), 0.12f, ECatImpactMaterial::Plastic },
		{ TEXT("gadget"), 0.12f, ECatImpactMaterial::Plastic },
		{ TEXT("glass"), 0.22f, ECatImpactMaterial::Glass },
		{ TEXT("bottle"), 0.22f, ECatImpactMaterial::Glass },
		{ TEXT("bowl"), 0.22f, ECatImpactMaterial::Ceramic },
		{ TEXT("pillow"), 0.35f, ECatImpactMaterial::Plush },
		{ TEXT("plush"), 0.35f, ECatImpactMaterial::Plush },
		{ TEXT("shoe"), 0.35f, ECatImpactMaterial::Plush },
		{ TEXT("fruit"), 0.22f, ECatImpactMaterial::Plush },
		{ TEXT("book"), 0.8f, ECatImpactMaterial::Book },
		{ TEXT("basket"), 0.8f, ECatImpactMaterial::Wood },
		{ TEXT("box"), 0.35f, ECatImpactMaterial::Book },
		{ TEXT("metal"), 0.4f, ECatImpactMaterial::Metal },
	};
	M = 0.3f;
	Mat = ECatImpactMaterial::Default;
	for (const FRow& R : Rows)
	{
		if (S == R.Cat)
		{
			M = R.Kg;
			Mat = R.Mat;
			return;
		}
	}
}

void ASwattableProp::ConfigureProp(FName InPropId, FName InCategory, float InMassKg, float InSizeCm)
{
	PropId = InPropId;
	Category = InCategory;
	float DefMass;
	CategoryDefaults(InCategory, DefMass, ImpactMaterial);
	MassKg = InMassKg > 0.f ? InMassKg : DefMass;
	SizeCm = InSizeCm > 0.f ? InSizeCm : 15.f;
	ApplyPhysicsSettings();
}

void ASwattableProp::ApplyPhysicsSettings()
{
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetCollisionProfileName(TEXT("SwattableProp"));
	Mesh->BodyInstance.bStartAwake = false;
	Mesh->BodyInstance.bUseCCD = true;
	Mesh->BodyInstance.bGenerateWakeEvents = true;
	Mesh->SetMassOverrideInKg(NAME_None, FMath::Clamp(MassKg, 0.02f, 8.f), true);
	Mesh->SetSimulatePhysics(true);
	Mesh->SetNotifyRigidBodyCollision(true);
}

void ASwattableProp::ApplyCollisionFixes()
{
	const ECollisionEnabled::Type Want = CatCollision::FixesEnabled() && GlassPart->GetStaticMesh() ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision;
	if (GlassPart->GetCollisionEnabled() != Want)
	{
		GlassPart->SetCollisionEnabled(Want);
	}
}

void ASwattableProp::BeginPlay()
{
	Super::BeginPlay();
	ApplyCollisionFixes();
	if (Category.IsNone())
	{
		Category = TEXT("figurine");
	}
	float DefMass = 0.3f;
	CategoryDefaults(Category, DefMass, ImpactMaterial);
	if (MassKg <= 0.f)
	{
		MassKg = DefMass;
	}
	ApplyPhysicsSettings();
	Mesh->PutRigidBodyToSleep();
	Mesh->OnComponentHit.AddDynamic(this, &ASwattableProp::OnPropHit);
	RestLocation = GetActorLocation();
	RestTransform = GetActorTransform();
}

void ASwattableProp::ResetToRest()
{
	Mesh->SetPhysicsLinearVelocity(FVector::ZeroVector);
	Mesh->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
	SetActorTransform(RestTransform, false, nullptr, ETeleportType::ResetPhysics);
	Mesh->PutRigidBodyToSleep();
	bKnockedOff = false;
}

bool ASwattableProp::IsAwayFromRest() const
{
	return Mesh->IsAnyRigidBodyAwake() || !GetActorTransform().Equals(RestTransform, 0.05f);
}

bool ASwattableProp::HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection)
{
	if (!Mesh->IsSimulatingPhysics())
	{
		return false;
	}
	LastSwiper = Swiper;
	const float M = FMath::Max(0.02f, Mesh->GetMass());
	// lighter things fly further; heavier things tip and slide
	const float DeltaV = FMath::Clamp(260.f / FMath::Pow(M, 0.35f), 80.f, 430.f);
	const FVector Dir = (SwipeDirection.GetSafeNormal() + FVector(0, 0, 0.18f)).GetSafeNormal();
	Mesh->WakeRigidBody();
	FVector At = PawLocation;
	FVector Closest;
	if (Mesh->GetClosestPointOnCollision(PawLocation, Closest) >= 0.f)
	{
		At = Closest;
	}
	// hit slightly above the centre of mass so it topples
	At.Z = FMath::Max(At.Z, Mesh->GetCenterOfMass().Z + SizeCm * 0.15f);
	Mesh->AddImpulseAtLocation(Dir * DeltaV * M, At);
	if (UCatAudioSubsystem* A = UCatAudioSubsystem::Get(this))
	{
		A->PlayImpact(At, ImpactMaterial, 0.35f, SizeCm);
	}
	SetActorTickEnabled(true);
	return true;
}

void ASwattableProp::OnPropHit(UPrimitiveComponent* HitComp, AActor* Other, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastImpactTime < 0.07)
	{
		return;
	}
	const float M = FMath::Max(0.02f, Mesh->GetMass());
	const float DeltaV = NormalImpulse.Size() / M; // cm/s of velocity change at the contact
	if (DeltaV < 35.f)
	{
		return;
	}
	LastImpactTime = Now;
	NumImpacts++;
	if (UCatAudioSubsystem* A = UCatAudioSubsystem::Get(this))
	{
		A->PlayImpact(Hit.ImpactPoint, ImpactMaterial, FMath::Clamp(DeltaV / 450.f, 0.08f, 1.2f), SizeCm);
	}
}

void ASwattableProp::Tick(float Dt)
{
	Super::Tick(Dt);
	if (!bKnockedOff && GetActorLocation().Z < RestLocation.Z - 35.f)
	{
		bKnockedOff = true;
		++NumKnockedOffTotal;
		if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
		{
			Ev->NotifyPropKnocked(this, LastSwiper.Get());
		}
	}
	if (!Mesh->IsAnyRigidBodyAwake())
	{
		SetActorTickEnabled(false);
	}
}

#undef LOCTEXT_NAMESPACE
