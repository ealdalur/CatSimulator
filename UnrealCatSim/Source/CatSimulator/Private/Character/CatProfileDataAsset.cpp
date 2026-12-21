#include "CatProfileDataAsset.h"
#include "Animation/AnimSequence.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"

UAnimSequence* UCatProfileDataAsset::ResolveClip(ECatClip Clip) const
{
	const FName Key(CatClips::Name(Clip));
	if (const TSoftObjectPtr<UAnimSequence>* Found = Clips.Find(Key))
	{
		if (UAnimSequence* Seq = Found->LoadSynchronous())
		{
			return Seq;
		}
	}
	if (AnimationFolder.IsEmpty())
	{
		return nullptr;
	}
	// Runtime fallback: suffix match inside the cat's import folder
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	TArray<FAssetData> Assets;
	Registry.GetAssetsByPath(FName(*AnimationFolder), Assets, true);
	for (const FAssetData& A : Assets)
	{
		if (A.AssetClassPath == UAnimSequence::StaticClass()->GetClassPathName() &&
			CatClips::FromName(A.AssetName.ToString()) == Clip)
		{
			return Cast<UAnimSequence>(A.GetAsset());
		}
	}
	return nullptr;
}

int32 UCatProfileDataAsset::CountResolvedClips() const
{
	int32 N = 0;
	for (int32 I = 0; I < (int32)ECatClip::MAX; ++I)
	{
		N += ResolveClip((ECatClip)I) != nullptr ? 1 : 0;
	}
	return N;
}

void UCatProfileDataAsset::ApplyBuiltInPersonality(UCatProfileDataAsset* P)
{
	if (!P)
	{
		return;
	}
	P->SignatureDance = CatClips::SignatureDance(P->CatId);
	switch (P->CatId)
	{
	case ECatId::Cheezit: // warm mellow lounger, heavyweight brawler
		P->VoicePitchHz = 410.f; P->VoiceBrightness = 0.32f; P->PurrDepth = 0.85f;
		P->CoatColorA = FLinearColor(0.93f, 0.66f, 0.43f); P->CoatColorB = FLinearColor(0.98f, 0.86f, 0.70f);
		P->Energy = 0.3f; P->Aggression = 0.55f; P->Climber = 0.35f;
		P->FavoritePerches = { "family_sectional", "family_chaise", "family_cat_tree_top", "master_bed", "pergola_couch", "living_sofa", "kid2_bed", "family_window_stool" };
		break;
	case ECatId::Oreo: // bright playful trill, counter cruiser, zoomies instigator
		P->VoicePitchHz = 640.f; P->VoiceBrightness = 0.75f; P->PurrDepth = 0.55f;
		P->CoatColorA = FLinearColor(0.42f, 0.36f, 0.30f); P->CoatColorB = FLinearColor(0.95f, 0.95f, 0.93f);
		P->Energy = 0.9f; P->Aggression = 0.45f; P->Climber = 0.6f;
		P->FavoritePerches = { "kitchen_counter", "rattan_tower_top", "dining_table", "stair_mid_landing", "coffee_table", "sink_counter", "kid2_dresser", "hallbath_vanity" };
		break;
	default: // crisp expressive tenor, agile high-perch climber, scrappy fighter
		P->VoicePitchHz = 540.f; P->VoiceBrightness = 0.6f; P->PurrDepth = 0.6f;
		P->CoatColorA = FLinearColor(0.03f, 0.03f, 0.035f); P->CoatColorB = FLinearColor(0.85f, 0.85f, 0.85f);
		P->Energy = 0.7f; P->Aggression = 0.8f; P->Climber = 0.95f;
		P->FavoritePerches = { "kitchen_peninsula", "office_cat_condo", "overlook_rail", "kid1_headboard_ledge", "kid1_bed", "bath1_vanity", "office_window_stool", "driveway_car_roof" };
		break;
	}
}
