#include "CatTypes.h"
#include "HAL/IConsoleManager.h"

DEFINE_LOG_CATEGORY(LogCatSim);

static TAutoConsoleVariable<int32> CVarCatCollisionFixes(
	TEXT("cat.CollisionFixes"), 1,
	TEXT("1: cats keep head, rump and ears out of walls, glass, ceilings and each other; mantles are swept; standing up checks for room; ")
	TEXT("doors stop at cats; door and prop glass is solid. 0: the old capsule-only behaviour (for comparisons)."));

bool CatCollision::FixesEnabled()
{
	return CVarCatCollisionFixes.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarCatMotionFixes(
	TEXT("cat.MotionFixes"), 1,
	TEXT("1: the cats walk up and down stairs on invisible ramps (paws still on the steps), tilt the body from fixed ground samples, ")
	TEXT("and the camera's height glides, it eases back out after a collision and it keeps out of the cat. 0: the old behaviour."));

bool CatMotion::FixesEnabled()
{
	return CVarCatMotionFixes.GetValueOnGameThread() != 0;
}

namespace CatClips
{
	static const TCHAR* GClipNames[] = {
		TEXT("Idle_Stand"), TEXT("Idle_Sit"), TEXT("Idle_Loaf"), TEXT("Stretch_BackArch"),
		TEXT("Walk"), TEXT("Trot"), TEXT("Gallop_Run"), TEXT("Crouch_Idle"), TEXT("Crouch_Stalk"),
		TEXT("Jump_Anticipation"), TEXT("Jump_Takeoff"), TEXT("Jump_Apex_Glide"), TEXT("Jump_Land_Absorb"),
		TEXT("Ledge_Mantle_Pullup"), TEXT("Swipe_Left_Paw"), TEXT("Swipe_Right_Paw"), TEXT("Sniff_Forward"),
		TEXT("Head_Bonk_Rub"), TEXT("Cuddle_Curl_Together"), TEXT("Fight_Arch_Hiss"), TEXT("Fight_Swipe_Combo_LR"),
		TEXT("Fight_Lunge_Pounce"), TEXT("Fight_Dodge_Hop"), TEXT("Fight_Tumble_Knockdown"),
		TEXT("Dance_01_Bipedal_Groove"), TEXT("Dance_02_Catwalk_Shuffle"), TEXT("Dance_03_Headspin_Breakdance"),
	};
	static_assert(UE_ARRAY_COUNT(GClipNames) == (int32)ECatClip::MAX, "clip table mismatch");

	const TCHAR* Name(ECatClip Clip)
	{
		const int32 I = (int32)Clip;
		return (I >= 0 && I < (int32)ECatClip::MAX) ? GClipNames[I] : TEXT("None");
	}

	bool IsLooping(ECatClip Clip)
	{
		switch (Clip)
		{
		case ECatClip::Idle_Stand: case ECatClip::Idle_Sit: case ECatClip::Idle_Loaf:
		case ECatClip::Walk: case ECatClip::Trot: case ECatClip::Gallop_Run:
		case ECatClip::Crouch_Idle: case ECatClip::Crouch_Stalk: case ECatClip::Jump_Apex_Glide:
		case ECatClip::Cuddle_Curl_Together: case ECatClip::Fight_Arch_Hiss: case ECatClip::Fight_Swipe_Combo_LR:
		case ECatClip::Dance_01_Bipedal_Groove: case ECatClip::Dance_02_Catwalk_Shuffle:
		case ECatClip::Dance_03_Headspin_Breakdance:
			return true;
		default:
			return false;
		}
	}

	ECatClip FromName(const FString& InName)
	{
		// Interchange may name clips "<Clip>", "<Cat>_<Clip>", "AS_<Cat>_<Clip>" ... match by suffix (longest first)
		int32 Best = -1;
		int32 BestLen = 0;
		for (int32 I = 0; I < (int32)ECatClip::MAX; ++I)
		{
			const FString N(GClipNames[I]);
			if (InName.EndsWith(N, ESearchCase::IgnoreCase) && N.Len() > BestLen)
			{
				Best = I;
				BestLen = N.Len();
			}
		}
		return Best >= 0 ? (ECatClip)Best : ECatClip::MAX;
	}

	ECatClip DanceForIndex(int32 Index)
	{
		switch (((Index % 3) + 3) % 3)
		{
		case 0: return ECatClip::Dance_01_Bipedal_Groove;
		case 1: return ECatClip::Dance_02_Catwalk_Shuffle;
		default: return ECatClip::Dance_03_Headspin_Breakdance;
		}
	}

	ECatClip SignatureDance(ECatId Cat)
	{
		switch (Cat)
		{
		case ECatId::Cheezit: return ECatClip::Dance_01_Bipedal_Groove;
		case ECatId::Oreo: return ECatClip::Dance_02_Catwalk_Shuffle;
		default: return ECatClip::Dance_03_Headspin_Breakdance;
		}
	}

	const TCHAR* CatName(ECatId Cat)
	{
		switch (Cat)
		{
		case ECatId::Cheezit: return TEXT("Cheezit");
		case ECatId::Oreo: return TEXT("Oreo");
		case ECatId::Tokoyami: return TEXT("Tokoyami");
		default: return TEXT("None");
		}
	}

	const TCHAR* CatDisplayName(ECatId Cat)
	{
		switch (Cat)
		{
		case ECatId::Cheezit: return TEXT("CHEEZIT");
		case ECatId::Oreo: return TEXT("OREO");
		case ECatId::Tokoyami: return TEXT("TOKOYAMI");
		default: return TEXT("");
		}
	}
}
