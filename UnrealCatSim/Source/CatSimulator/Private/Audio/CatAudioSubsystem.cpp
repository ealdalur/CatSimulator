#include "CatAudioSubsystem.h"
#include "Engine/World.h"
#include "FurTuftBurst.h"

void UCatAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	P.ObjectFlags |= RF_Transient;
	while (Pool.Num() < PoolSize)
	{
		ACatAudioEmitter* E = InWorld.SpawnActor<ACatAudioEmitter>(ACatAudioEmitter::StaticClass(), FTransform(FVector(0, 0, -50000.f)), P);
		if (!E)
		{
			break;
		}
		E->LastUse = -1.0e9; // never used: first in line
		Pool.Add(E);
	}
	AFurTuftBurst::Prewarm(&InWorld, 4);
}

UCatAudioSubsystem* UCatAudioSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UCatAudioSubsystem>() : nullptr;
}

ACatAudioEmitter* UCatAudioSubsystem::Acquire(const FVector& Location, float MinGap)
{
	UWorld* W = GetWorld();
	const double Now = W->GetTimeSeconds();
	Pool.RemoveAll([](const TObjectPtr<ACatAudioEmitter>& E) { return !IsValid(E); });
	// re-use an emitter that is already right here (keeps voices of one object together)
	for (ACatAudioEmitter* E : Pool)
	{
		if (FVector::DistSquared(E->GetActorLocation(), Location) < 25.f * 25.f)
		{
			E->LastUse = Now;
			return E;
		}
	}
	if (Pool.Num() < PoolSize)
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		P.ObjectFlags |= RF_Transient;
		ACatAudioEmitter* E = W->SpawnActor<ACatAudioEmitter>(ACatAudioEmitter::StaticClass(), FTransform(Location), P);
		if (E)
		{
			E->LastUse = Now;
			Pool.Add(E);
			return E;
		}
	}
	ACatAudioEmitter* Oldest = nullptr;
	for (ACatAudioEmitter* E : Pool)
	{
		if (!Oldest || E->LastUse < Oldest->LastUse)
		{
			Oldest = E;
		}
	}
	if (Oldest)
	{
		if (Now - Oldest->LastUse < MinGap)
		{
			return nullptr; // everything busy: drop rather than cut a ringing voice
		}
		Oldest->SetActorLocation(Location);
		Oldest->LastUse = Now;
	}
	return Oldest;
}

void UCatAudioSubsystem::PlayImpact(const FVector& Location, ECatImpactMaterial Material, float Intensity, float SizeCm)
{
	if (ACatAudioEmitter* E = Acquire(Location, 0.05f))
	{
		E->Synth->TriggerImpact(Material, Intensity, SizeCm);
		++NumImpactsPlayed;
	}
}

void UCatAudioSubsystem::PlayFoley(const FVector& Location, ECatFoley Foley, float Intensity, float Duration)
{
	if (ACatAudioEmitter* E = Acquire(Location, 0.f))
	{
		E->Synth->TriggerFoley(Foley, Intensity, Duration);
		++NumFoleyPlayed;
	}
}
