#include "EasterEggTrigger.h"
#include "CatCharacter.h"
#include "CatCombatComponent.h"
#include "CatSocialComponent.h"
#include "CatEventSubsystem.h"
#include "CatAudioSubsystem.h"
#include "CatFxSynthComponents.h"
#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/World.h"

#define LOCTEXT_NAMESPACE "CatEggs"

AEasterEggTrigger::AEasterEggTrigger()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	Box = CreateDefaultSubobject<UBoxComponent>(TEXT("Box"));
	RootComponent = Box;
	Box->SetBoxExtent(FVector(25.f));
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionObjectType(ECC_WorldDynamic);
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Box->SetCanEverAffectNavigation(false);
	Box->SetGenerateOverlapEvents(false);

	Music = CreateDefaultSubobject<UCatMusicSynthComponent>(TEXT("Music"));
	Music->SetupAttachment(Box);

	Glow = CreateDefaultSubobject<UPointLightComponent>(TEXT("Glow"));
	Glow->SetupAttachment(Box);
	Glow->SetIntensityUnits(ELightUnits::Candelas);
	Glow->SetIntensity(0.f);
	Glow->SetAttenuationRadius(320.f);
	Glow->SetCastShadows(true);
	Glow->SetVisibility(false);
}

void AEasterEggTrigger::ConfigureEgg(FName InId, const FString& GrooveName, const FString& DanceName, FVector BoxMin, FVector BoxMax)
{
	EggId = InId;
	if (GrooveName.Equals(TEXT("TV"), ESearchCase::IgnoreCase) || GrooveName.Contains(TEXT("Chip")))
	{
		Groove = ECatGroove::Chiptune;
		GlowColor = FLinearColor(0.35f, 0.55f, 1.f);
	}
	else if (GrooveName.Contains(TEXT("Break"), ESearchCase::IgnoreCase))
	{
		Groove = ECatGroove::Breakbeat;
		GlowColor = FLinearColor(1.f, 0.25f, 0.75f);
	}
	else
	{
		Groove = ECatGroove::Studio;
		GlowColor = FLinearColor(1.f, 0.7f, 0.35f);
	}
	const ECatClip C = CatClips::FromName(DanceName);
	DanceClip = C == ECatClip::MAX ? ECatClip::Dance_01_Bipedal_Groove : C;
	const FVector Min = BoxMin.ComponentMin(BoxMax);
	const FVector Max = BoxMin.ComponentMax(BoxMax);
	SetActorLocation((Min + Max) * 0.5f);
	// generous swipe volume: at least 30 cm per axis so a paw from the floor or a perch reaches it
	Box->SetBoxExtent(((Max - Min) * 0.5f).ComponentMax(FVector(15.f)) + FVector(6.f));
}

void AEasterEggTrigger::BeginPlay()
{
	Super::BeginPlay();
	// Reach: extend the swipe volume down to the surface the object sits on / hangs above
	// (TV console, studio desk, floor) so a cat standing there can paw it.
	const FVector C = Box->GetComponentLocation();
	const FVector E = Box->GetScaledBoxExtent();
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(EggFloor), true, this);
	const FVector From(C.X, C.Y, C.Z - E.Z - 1.f);
	if (GetWorld()->LineTraceSingleByChannel(Hit, From, From - FVector(0, 0, 260.f), ECC_Visibility, Q) && Hit.ImpactNormal.Z > 0.6f)
	{
		const float Bottom = Hit.ImpactPoint.Z;
		const float Top = C.Z + E.Z;
		const float NewHalf = (Top - Bottom) * 0.5f;
		Box->SetBoxExtent(FVector(E.X + 10.f, E.Y + 10.f, NewHalf) / Box->GetComponentScale(), true);
		SetActorLocation(FVector(C.X, C.Y, Bottom + NewHalf));
	}
}

bool AEasterEggTrigger::HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection)
{
	if (bActive)
	{
		Deactivate();
	}
	else
	{
		Activate(Swiper);
	}
	return true;
}

void AEasterEggTrigger::Activate(ACatCharacter* Swiper)
{
	bActive = true;
	ActiveTime = 0.f;
	NumActivations++;
	UE_LOG(LogCatSim, Log, TEXT("Easter egg %s activated by %s"), *EggId.ToString(), Swiper ? CatClips::CatDisplayName(Swiper->CatId) : TEXT("script"));
	Music->SetGroove(Groove, 0.85f);
	Glow->SetVisibility(true);
	Glow->SetLightColor(GlowColor);
	Glow->SetIntensity(18.f);
	SetActorTickEnabled(true);
	if (UCatAudioSubsystem* A = UCatAudioSubsystem::Get(this))
	{
		A->PlayFoley(GetActorLocation(), ECatFoley::Ding, 0.6f);
	}
	Dancers.Reset();
	if (Swiper)
	{
		Swiper->FaceLocation(GetActorLocation());
		Swiper->StartDance(DanceClip, 0.f);
		Dancers.Add(Swiper);
	}
	// housemates within earshot join in (unless busy fighting or cuddling)
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		for (const TWeakObjectPtr<ACatCharacter>& W : Ev->GetCats())
		{
			ACatCharacter* O = W.Get();
			if (!O || O == Swiper || O->IsPlayerCat() || FVector::Dist(O->GetActorLocation(), GetActorLocation()) > JoinRadius)
			{
				continue;
			}
			if ((O->CombatComp && O->CombatComp->IsInFight()) || (O->SocialComp && O->SocialComp->IsBusy()))
			{
				continue;
			}
			O->StartDance(DanceClip, FMath::FRandRange(10.f, 22.f));
			Dancers.Add(O);
		}
		const FString Who = Swiper ? CatClips::CatDisplayName(Swiper->CatId) : TEXT("The house");
		Ev->Toast(FText::Format(LOCTEXT("EggOn", "Easter egg! {0} drops the {1}"), FText::FromString(Who),
			FText::FromString(FString(CatClips::Name(DanceClip)).Replace(TEXT("_"), TEXT(" ")))), 3.f);
	}
}

void AEasterEggTrigger::Deactivate()
{
	bActive = false;
	Music->SetGroove(ECatGroove::None, 0.f);
	Glow->SetIntensity(0.f);
	Glow->SetVisibility(false);
	for (const TWeakObjectPtr<ACatCharacter>& W : Dancers)
	{
		if (ACatCharacter* D = W.Get())
		{
			if (D->IsDancing() && D->GetDanceClip() == DanceClip)
			{
				D->StopDance();
			}
		}
	}
	Dancers.Reset();
}

void AEasterEggTrigger::Tick(float Dt)
{
	Super::Tick(Dt);
	if (!bActive)
	{
		SetActorTickEnabled(false);
		return;
	}
	ActiveTime += Dt;
	// beat-synced light pulse
	const float Bpm = Groove == ECatGroove::Chiptune ? 140.f : Groove == ECatGroove::Breakbeat ? 128.f : 96.f;
	const float Beat = FMath::Frac(ActiveTime * Bpm / 60.f);
	Glow->SetIntensity(8.f + 22.f * FMath::Exp(-Beat * 6.f));
	if (Groove == ECatGroove::Chiptune)
	{
		const float H = FMath::Frac(ActiveTime * 0.25f) * 360.f;
		Glow->SetLightColor(FLinearColor::MakeFromHSV8((uint8)(H / 360.f * 255.f), 140, 255));
	}
	if (ActiveTime > SessionLength)
	{
		Deactivate();
	}
}

#undef LOCTEXT_NAMESPACE
