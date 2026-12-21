// Automation tests (Session Frontend / -ExecCmds="Automation RunTests CatSim").
// Pure-logic checks; the in-map gates run through ACatVerificationRunner (-CatVerify).
#include "Misc/AutomationTest.h"
#include "CatTypes.h"
#include "CatJumpComponent.h"
#include "CatWorldData.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCatBallisticSolverTest, "CatSim.Jump.BallisticSolver",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FCatBallisticSolverTest::RunTest(const FString& Parameters)
{
	const float G = 1600.f;
	FRandomStream Rng(7931);
	for (int32 I = 0; I < 400; ++I)
	{
		const FVector Start(Rng.FRandRange(-500, 500), Rng.FRandRange(-500, 500), Rng.FRandRange(0, 300));
		const FVector Target = Start + FVector(Rng.FRandRange(-260, 260), Rng.FRandRange(-260, 260), Rng.FRandRange(-150, 215));
		const float Clear = Rng.FRandRange(10.f, 60.f);
		FVector V;
		float T = 0.f, Apex = 0.f;
		if (!TestTrue(TEXT("solver returns a solution"), UCatJumpComponent::SolveBallistic(Start, Target, G, Clear, V, T, Apex)))
		{
			return false;
		}
		const FVector End = Start + V * T + FVector(0, 0, -0.5f * G * T * T);
		TestTrue(FString::Printf(TEXT("lands on target (err %.3f)"), FVector::Dist(End, Target)), FVector::Dist(End, Target) < 0.5f);
		const float TApex = V.Z / G;
		const float ZApex = Start.Z + V.Z * TApex - 0.5f * G * TApex * TApex;
		TestTrue(TEXT("apex clears both ends"), ZApex >= FMath::Max(Start.Z, Target.Z) + Clear - 0.5f);
		TestTrue(TEXT("reported apex matches"), FMath::Abs(ZApex - Apex) < 0.5f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCatClipNamesTest, "CatSim.Anim.ClipNames",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FCatClipNamesTest::RunTest(const FString& Parameters)
{
	for (int32 I = 0; I < (int32)ECatClip::MAX; ++I)
	{
		const ECatClip C = (ECatClip)I;
		TestEqual(FString::Printf(TEXT("round trip %s"), CatClips::Name(C)), (int32)CatClips::FromName(CatClips::Name(C)), I);
	}
	TestEqual(TEXT("Cheezit signature"), (int32)CatClips::SignatureDance(ECatId::Cheezit), (int32)ECatClip::Dance_01_Bipedal_Groove);
	TestEqual(TEXT("Oreo signature"), (int32)CatClips::SignatureDance(ECatId::Oreo), (int32)ECatClip::Dance_02_Catwalk_Shuffle);
	TestEqual(TEXT("Tokoyami signature"), (int32)CatClips::SignatureDance(ECatId::Tokoyami), (int32)ECatClip::Dance_03_Headspin_Breakdance);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCatManifestTest, "CatSim.Data.Manifests",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FCatManifestTest::RunTest(const FString& Parameters)
{
	TArray<FCatPerch> Perches;
	TArray<FCatCameraShot> Cams;
	TArray<FCatLawn> Lawns;
	if (!TestTrue(TEXT("manifests load"), UCatWorldData::LoadFromFolder(UCatWorldData::DataFolder(), Perches, Cams, Lawns)))
	{
		return false;
	}
	TestTrue(FString::Printf(TEXT(">= 15 perches (%d)"), Perches.Num()), Perches.Num() >= 15);
	// Every perch must lie on the hero lot: the union of the hero static meshes' bounds from world_layout.json
	// (house, yards, driveway), plus 1 m.
	FBox Lot(ForceInit);
	{
		FString Text;
		TSharedPtr<FJsonObject> Layout;
		if (TestTrue(TEXT("world_layout.json loads"), FFileHelper::LoadFileToString(Text, *FPaths::Combine(UCatWorldData::DataFolder(), TEXT("world_layout.json"))))
			&& TestTrue(TEXT("world_layout.json parses"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Layout) && Layout.IsValid()))
		{
			const TArray<TSharedPtr<FJsonValue>>* Statics = nullptr;
			if (Layout->TryGetArrayField(TEXT("hero_static"), Statics))
			{
				for (const TSharedPtr<FJsonValue>& V : *Statics)
				{
					for (const TCHAR* Key : { TEXT("bbox_min_ue"), TEXT("bbox_max_ue") })
					{
						const TArray<TSharedPtr<FJsonValue>>* C = nullptr;
						if (V->AsObject()->TryGetArrayField(Key, C) && C->Num() == 3)
						{
							Lot += FVector((*C)[0]->AsNumber(), (*C)[1]->AsNumber(), (*C)[2]->AsNumber());
						}
					}
				}
			}
		}
	}
	TestTrue(TEXT("hero lot bounds"), Lot.IsValid != 0);
	Lot = Lot.ExpandBy(100.0);
	for (const FCatPerch& P : Perches)
	{
		TestTrue(FString::Printf(TEXT("perch %s on the hero lot"), *P.Id.ToString()),
			P.Top.X >= Lot.Min.X && P.Top.X <= Lot.Max.X && P.Top.Y >= Lot.Min.Y && P.Top.Y <= Lot.Max.Y);
	}
	for (const TCHAR* Ref : { TEXT("Cam_01"), TEXT("Cam_04"), TEXT("Cam_07"), TEXT("Cam_09"), TEXT("Cam_13") })
	{
		bool bFound = false;
		for (const FCatCameraShot& C : Cams)
		{
			bFound |= C.Name.ToString().StartsWith(Ref);
		}
		TestTrue(FString::Printf(TEXT("reference camera %s"), Ref), bFound);
	}
	TestTrue(TEXT("lawns present"), Lawns.Num() > 0);
	return true;
}

#endif
