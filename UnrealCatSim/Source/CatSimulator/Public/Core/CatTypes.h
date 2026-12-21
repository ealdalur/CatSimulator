// Cat Simulator - shared gameplay types.
#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "CatTypes.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogCatSim, Log, All);

class ACatCharacter;

/** The three resident cats of House 7931. */
UENUM(BlueprintType)
enum class ECatId : uint8
{
	Cheezit = 0,
	Oreo = 1,
	Tokoyami = 2,
	None = 255 UMETA(Hidden)
};

/** All 27 embedded animation clips shared by the identical 31-bone GeneralSkeleton. */
UENUM(BlueprintType)
enum class ECatClip : uint8
{
	Idle_Stand,
	Idle_Sit,
	Idle_Loaf,
	Stretch_BackArch,
	Walk,
	Trot,
	Gallop_Run,
	Crouch_Idle,
	Crouch_Stalk,
	Jump_Anticipation,
	Jump_Takeoff,
	Jump_Apex_Glide,
	Jump_Land_Absorb,
	Ledge_Mantle_Pullup,
	Swipe_Left_Paw,
	Swipe_Right_Paw,
	Sniff_Forward,
	Head_Bonk_Rub,
	Cuddle_Curl_Together,
	Fight_Arch_Hiss,
	Fight_Swipe_Combo_LR,
	Fight_Lunge_Pounce,
	Fight_Dodge_Hop,
	Fight_Tumble_Knockdown,
	Dance_01_Bipedal_Groove,
	Dance_02_Catwalk_Shuffle,
	Dance_03_Headspin_Breakdance,
	MAX UMETA(Hidden)
};

namespace CatClips
{
	CATSIMULATOR_API const TCHAR* Name(ECatClip Clip);
	CATSIMULATOR_API bool IsLooping(ECatClip Clip);
	CATSIMULATOR_API ECatClip FromName(const FString& Name);
	CATSIMULATOR_API ECatClip DanceForIndex(int32 Index);
	CATSIMULATOR_API ECatClip SignatureDance(ECatId Cat);
	CATSIMULATOR_API const TCHAR* CatName(ECatId Cat);
	CATSIMULATOR_API const TCHAR* CatDisplayName(ECatId Cat);
}

/** High-level behaviour posture that the anim instance maps to clips. */
UENUM(BlueprintType)
enum class ECatPosture : uint8
{
	Locomotion,
	Sit,
	Loaf,
	Crouch,
	Dance,
	Cuddle,
	FightStance,
	Knockdown,
	Airborne,
	Mantle
};

/** Surfaces for footsteps (mirrors the UPhysicalMaterial assets PM_*). */
UENUM(BlueprintType)
enum class ECatSurface : uint8
{
	WoodLVP,
	Tile,
	Quartz,
	RugPlush,
	LawnGrass,
	Concrete,
	Fabric,
	Metal,
	Default
};

/** Impact material for modal synthesis of prop collisions. */
UENUM(BlueprintType)
enum class ECatImpactMaterial : uint8
{
	Glass,
	Ceramic,
	Plastic,
	Plush,
	Book,
	Metal,
	Wood,
	Default
};

/** Music grooves synthesised by the music synth. */
UENUM(BlueprintType)
enum class ECatGroove : uint8
{
	None,
	SelectionFunk,
	Studio,
	Chiptune,
	Breakbeat,
	/** Attract / demo mode: slow generative felt piano + pad + reverb (stereo). */
	Calm
};

/** Procedural voice events. */
UENUM(BlueprintType)
enum class ECatVoice : uint8
{
	PurrStart,
	TagYoureIt,
	LandThump,
	Meow,
	Chirp,
	Trill,
	Hiss,
	Yowl,
	DefeatYowl,
	Bap,
	Whoosh,
	Sniff
};

/** Result categories of a universal paw swipe. */
UENUM(BlueprintType)
enum class ESwipeTargetKind : uint8
{
	None,
	Door,
	EasterEgg,
	Cat,
	Props
};

UINTERFACE(MinimalAPI, BlueprintType)
class UCatInteractable : public UInterface
{
	GENERATED_BODY()
};

/** Anything a cat can paw-swipe (doors, easter eggs, the Roborock, props). */
class CATSIMULATOR_API ICatInteractable
{
	GENERATED_BODY()
public:
	/** Lower = higher priority (1 door, 2 easter egg, 3 cat, 4 prop). */
	virtual int32 GetSwipePriority() const = 0;
	/** Return true if the swipe was consumed. */
	virtual bool HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection) = 0;
};
