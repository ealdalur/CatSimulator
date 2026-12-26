// Keeps the cat's whole body, not just its upright capsule, out of walls, glass, ceilings and other cats.
// Unreal sweeps one upright capsule per character (20 cm wide, 26 cm tall), but the cat is ~36 cm from nose to rump and
// its ears stand ~8 cm above the capsule. After the movement component has moved the cat each frame, this sweeps a head
// sphere and a rump sphere out from the capsule axis (and, in the air, a sphere up to the ear tips) and moves the cat
// back, swept, by whatever the sweep could not reach. The same spheres are placed as query-only CatBody shapes that the
// other cats' sweeps hit, so cats no longer sink into each other. Measurements come from the skeletal mesh.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CatBodyClearanceComponent.generated.h"

class ACatCharacter;
class USkeletalMesh;
struct FHitResult;
struct FCollisionQueryParams;
struct FCollisionResponseParams;

/** A body sphere swept from the capsule axis (Start) out to its centre (End). */
struct FCatBodySphere
{
	FVector Start = FVector::ZeroVector;
	FVector End = FVector::ZeroVector;
	float Radius = 0.f;
};

UCLASS(ClassGroup = (Cat))
class CATSIMULATOR_API UCatBodyClearanceComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UCatBodyClearanceComponent();

	/** Nose reach, head / pelvis heights and ear tips from the reference pose. MeshRelative: the mesh's transform
	 *  relative to the capsule centre; StandHalfHeight: the standing capsule half height. */
	void MeasureBody(const USkeletalMesh* Mesh, const FTransform& MeshRelative, float StandHalfHeight);

	/** The head and rump spheres for the capsule's current size (standing or crouched) and facing. */
	void GetBodySpheres(FCatBodySphere& OutHead, FCatBodySphere& OutRump) const;
	/** The same for a given facing (unit, horizontal). */
	void GetBodySpheresFacing(const FVector& Fwd, FCatBodySphere& OutHead, FCatBodySphere& OutRump) const;
	/** Ear tips above the capsule bottom while standing (cm). */
	float GetEarTop() const { return EarTop; }
	float GetNoseReach() const { return NoseReach; }
	/** True while this cat moves itself out of contacts (false while sitting, fighting, cuddling, mantling...). */
	bool IsResolving() const { return bResolving; }

	/** Verification counters. */
	int32 NumPushes = 0;
	int32 NumLedgeHolds = 0;
	int32 NumTurns = 0;
	float MaxPushCm = 0.f;

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	ACatCharacter* Cat() const;
	bool ShouldResolve() const;
	/** Stand-up check: the capsule regains its standing radius only where there is room for it. */
	void GrowStandRadius();
	/** How far (cm) the sphere is short of its full reach along Dir; 0 when it is clear or the contact is a step. */
	float Reach(const FCatBodySphere& S, const FVector& Dir, FHitResult& OutHit) const;
	/** In the air: how far the ear sphere is short of the ear tips (cm), against ceilings and shelves. */
	float Headroom(FHitResult& OutHit) const;
	/** The contact is part of something too tall to step onto (walking) or to land on (in the air). */
	bool IsTallObstacle(const FHitResult& Hit, const FVector& Dir, const FVector& Axis, float BottomZ) const;
	/** Floor within reach under the capsule placed at Centre (a pushed cat must not be shoved off a ledge). */
	bool HasFloorUnder(const FVector& Centre, float Below) const;
	void WorldQuery(FCollisionQueryParams& Q, FCollisionResponseParams& R) const;
	/** Where the body cannot back off (the haunches at a ledge: a sill, a shelf), turn it until head and haunches are
	 *  clear, the way a cat stands along a window rather than face-first in it. */
	void TurnClear(float Dt, const FVector& Fwd);
	void PlaceBodyShapes();

	float NoseReach = 21.f;
	float HeadHeight = 23.6f;
	float HeadRadius = 6.f;
	float RumpReach = 15.f;
	float RumpHeight = 18.6f;
	float RumpRadius = 7.f;
	float EarTop = 33.f;
	bool bResolving = false;
};
