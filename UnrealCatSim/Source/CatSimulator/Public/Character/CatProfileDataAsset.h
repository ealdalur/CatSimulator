// Data-driven description of one resident cat (mesh, 27 clips, voice, coat colours).
#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "CatTypes.h"
#include "CatProfileDataAsset.generated.h"

class USkeletalMesh;
class UAnimSequence;
class UGroomAsset;
class UGroomBindingAsset;

UCLASS(BlueprintType)
class CATSIMULATOR_API UCatProfileDataAsset : public UPrimaryDataAsset
{
	GENERATED_BODY()
public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat")
	ECatId CatId = ECatId::Cheezit;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat")
	FText DisplayName;

	/** Swappable: point this at a higher-poly mesh or a Groom-ready mesh with zero gameplay changes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat")
	TSoftObjectPtr<USkeletalMesh> Mesh;

	/** Optional strand fur (Unreal Groom) and its binding to Mesh, from Models/Cats/<cat>.fur (tools/cats/groom.py).
	 *  Empty = the mesh alone. Filled by tools/ue_build_world.py. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Look")
	TSoftObjectPtr<UGroomAsset> Fur;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Look")
	TSoftObjectPtr<UGroomBindingAsset> FurBinding;

	/** The mesh carries shell fur (tools/cats/shells.py): the real-time modes soften it with the fur filter (the mesh
	 *  writes custom depth). Set by tools/ue_build_world.py from the mesh's materials. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Look")
	bool bShellFur = false;

	/** Clip name (ECatClip as string) -> sequence. Filled by tools/ue_build_world.py. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Animation")
	TMap<FName, TSoftObjectPtr<UAnimSequence>> Clips;

	/** Content folder searched at runtime for any clip missing from Clips (suffix match). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Animation")
	FString AnimationFolder;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Animation")
	ECatClip SignatureDance = ECatClip::Dance_01_Bipedal_Groove;

	/** Base meow pitch (Hz) and timbre for the formant voice synth. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Voice")
	float VoicePitchHz = 480.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Voice")
	float VoiceBrightness = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Voice")
	float PurrDepth = 0.5f;

	/** Coat colours used for fur-tuft bursts. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Look")
	FLinearColor CoatColorA = FLinearColor(0.9f, 0.7f, 0.5f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|Look")
	FLinearColor CoatColorB = FLinearColor(1.f, 1.f, 1.f);

	/** Behaviour personality for housemate AI. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|AI")
	float Energy = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|AI")
	float Aggression = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|AI")
	float Climber = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cat|AI")
	TArray<FName> FavoritePerches;

	UFUNCTION(BlueprintCallable, Category = "Cat")
	UAnimSequence* ResolveClip(ECatClip Clip) const;

	UFUNCTION(BlueprintCallable, Category = "Cat")
	int32 CountResolvedClips() const;

	static void ApplyBuiltInPersonality(UCatProfileDataAsset* Profile);
};
