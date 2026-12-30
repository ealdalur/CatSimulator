#include "CatWorldData.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	TSharedPtr<FJsonObject> LoadJson(const FString& Path)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			return nullptr;
		}
		TSharedPtr<FJsonObject> Obj;
		TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(R, Obj))
		{
			UE_LOG(LogCatSim, Warning, TEXT("Bad JSON: %s"), *Path);
			return nullptr;
		}
		return Obj;
	}

	FVector Vec(const TSharedPtr<FJsonObject>& O, const FString& Field, const FVector& Default = FVector::ZeroVector)
	{
		const TArray<TSharedPtr<FJsonValue>>* A;
		if (O.IsValid() && O->TryGetArrayField(Field, A) && A->Num() >= 3)
		{
			return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		}
		return Default;
	}

	ECatId CatFromString(const FString& S)
	{
		if (S.Equals(TEXT("cheezit"), ESearchCase::IgnoreCase)) return ECatId::Cheezit;
		if (S.Equals(TEXT("oreo"), ESearchCase::IgnoreCase)) return ECatId::Oreo;
		if (S.Equals(TEXT("tokoyami"), ESearchCase::IgnoreCase)) return ECatId::Tokoyami;
		return ECatId::None;
	}
}

FString UCatWorldData::DataFolder()
{
	return FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Data"));
}

bool UCatWorldData::LoadFromFolder(const FString& Folder, TArray<FCatPerch>& OutPerches, TArray<FCatCameraShot>& OutCams, TArray<FCatLawn>& OutLawns)
{
	bool bAny = false;
	if (TSharedPtr<FJsonObject> P = LoadJson(FPaths::Combine(Folder, TEXT("perches_manifest.json"))))
	{
		for (const TSharedPtr<FJsonValue>& V : P->GetArrayField(TEXT("perches")))
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FCatPerch X;
			X.Id = FName(O->GetStringField(TEXT("id")));
			X.Kind = FName(O->GetStringField(TEXT("kind")));
			X.Top = Vec(O, TEXT("top_ue"));
			const TArray<TSharedPtr<FJsonValue>>* Ext;
			if (O->TryGetArrayField(TEXT("extent_cm"), Ext) && Ext->Num() >= 2)
			{
				X.Extent = FVector2D((*Ext)[0]->AsNumber(), (*Ext)[1]->AsNumber());
			}
			const TArray<TSharedPtr<FJsonValue>>* Cats;
			if (O->TryGetArrayField(TEXT("cats"), Cats))
			{
				for (const TSharedPtr<FJsonValue>& C : *Cats)
				{
					const ECatId Id = CatFromString(C->AsString());
					if (Id != ECatId::None) X.Cats.Add(Id);
				}
			}
			OutPerches.Add(X);
		}
		bAny = true;
	}
	if (TSharedPtr<FJsonObject> C = LoadJson(FPaths::Combine(Folder, TEXT("cameras_manifest.json"))))
	{
		for (const TSharedPtr<FJsonValue>& V : C->GetArrayField(TEXT("cameras")))
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FCatCameraShot S;
			S.Name = FName(O->GetStringField(TEXT("name")));
			S.Position = Vec(O, TEXT("pos_ue"));
			S.Forward = Vec(O, TEXT("forward_ue"), FVector::ForwardVector).GetSafeNormal();
			S.Up = Vec(O, TEXT("up_ue"), FVector::UpVector).GetSafeNormal();
			S.HFovDeg = (float)O->GetNumberField(TEXT("hfov_deg"));
			S.EvExposure = (float)O->GetNumberField(TEXT("ev_exposure"));
			S.bOutdoor = O->GetStringField(TEXT("env_mode")).Contains(TEXT("out"));
			const TArray<TSharedPtr<FJsonValue>>* Asp;
			if (O->TryGetArrayField(TEXT("aspect"), Asp) && Asp->Num() >= 2)
			{
				S.Aspect = FIntPoint((int32)(*Asp)[0]->AsNumber(), (int32)(*Asp)[1]->AsNumber());
			}
			OutCams.Add(S);
		}
		bAny = true;
	}
	if (TSharedPtr<FJsonObject> L = LoadJson(FPaths::Combine(Folder, TEXT("lawns_manifest.json"))))
	{
		for (const TSharedPtr<FJsonValue>& V : L->GetArrayField(TEXT("lawns")))
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FCatLawn X;
			X.Name = FName(O->GetStringField(TEXT("name")));
			X.bHero = O->GetBoolField(TEXT("hero"));
			FString Fam;
			if (O->TryGetStringField(TEXT("family"), Fam))
			{
				X.Family = FName(Fam);
			}
			X.Bounds = FBox(Vec(O, TEXT("min_ue")), Vec(O, TEXT("max_ue")));
			OutLawns.Add(X);
		}
		bAny = true;
	}
	return bAny;
}

void UCatWorldData::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const FString Folder = DataFolder();
	bLoaded = LoadFromFolder(Folder, Perches, Cameras, Lawns);
	if (TSharedPtr<FJsonObject> L = LoadJson(FPaths::Combine(Folder, TEXT("lighting_manifest.json"))))
	{
		const TSharedPtr<FJsonObject> Sun = L->GetObjectField(TEXT("sun"));
		SunRayDirection = Vec(Sun, TEXT("ray_dir_ue"), SunRayDirection).GetSafeNormal();
		const FVector Col = Vec(Sun, TEXT("color"), FVector(1, 0.855, 0.675));
		SunColor = FLinearColor(Col.X, Col.Y, Col.Z);
		SunAngleDeg = (float)Sun->GetNumberField(TEXT("angle_deg"));
		SunStrengthBlender = (float)Sun->GetNumberField(TEXT("strength_w_m2"));
	}
	if (TSharedPtr<FJsonObject> E = LoadJson(FPaths::Combine(Folder, TEXT("easter_eggs_manifest.json"))))
	{
		const TSharedPtr<FJsonObject>* Rob;
		if (E->TryGetObjectField(TEXT("roborock"), Rob))
		{
			RoborockSpawn = Vec(*Rob, TEXT("spawn_ue"), RoborockSpawn);
		}
	}
	UE_LOG(LogCatSim, Log, TEXT("CatWorldData: %d perches, %d cameras, %d lawns from %s"), Perches.Num(), Cameras.Num(), Lawns.Num(), *Folder);
}

UCatWorldData* UCatWorldData::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UCatWorldData>() : nullptr;
}

const FCatCameraShot* UCatWorldData::FindCamera(const FString& Prefix) const
{
	return Cameras.FindByPredicate([&Prefix](const FCatCameraShot& S) { return S.Name.ToString().StartsWith(Prefix); });
}

const FCatPerch* UCatWorldData::FindPerch(FName Id) const
{
	return Perches.FindByPredicate([Id](const FCatPerch& P) { return P.Id == Id; });
}
