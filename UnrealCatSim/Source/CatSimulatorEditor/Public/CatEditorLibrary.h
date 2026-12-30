// Editor-only helpers for tools/ue_build_world.py (exposed to Python as unreal.CatEditorLibrary).
// Builds the spec's hand-tuned master materials as real material graphs, material instances that
// inherit textures from the Interchange glTF instances, the MPC, and brush volumes.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "CatTypes.h"
#include "CatEditorLibrary.generated.h"

class UMaterial;
class UMaterialInterface;
class UMaterialInstanceConstant;
class UMaterialParameterCollection;
class UStaticMesh;
class AVolume;
class UTexture;
class USkeletalMesh;
class UAnimSequence;
class UCatProfileDataAsset;
class UGroomAsset;
class UGroomBindingAsset;

UENUM(BlueprintType)
enum class ECatMasterMaterial : uint8
{
	WindowGlassClear,   // ThinTranslucent, transmittance (0.95,0.97,0.96), opacity 0.06, roughness 0.02, specular 0.9, IOR 1.5
	GlassFrosted,       // ThinTranslucent, roughness 0.38, transmittance (0.88,0.90,0.90)
	PoolWater,          // SingleLayerWater, roughness 0.03, procedural ripple normal
	FoliageCurtain,     // TwoSidedFoliage, SubsurfaceColor = BaseColor * 0.65
	CatCoatCloth,       // Cloth (Cheezit / Oreo)
	CatCoatSpecular,    // DefaultLit, specular 0.12 (Tokoyami)
	CatEye,             // ClearCoat: roughness 0.08, clear coat 0.35, clear coat roughness 0.03; raster catchlight
	VehiclePaint,       // ClearCoat car paint, colour from PerInstanceCustomData[0..2]
	GrassTuft,          // two-sided foliage, wind + cat bending WPO from MPC_CatWorld
	LandingRing,        // unlit translucent ring
	FurTuft,            // simple lit tuft, "Color" parameter
	OpaqueTextured,     // DefaultLit textured master (BaseColorTex/Tint/NormalTex/Roughness)
	SkyDome,            // unlit IsSky dome: SkyCube (long-lat cubemap, rotated -90 deg to the exporter's +X-centred bake) * SkyScale
	ViewTransform,      // post-process, replaces the tonemapper: exposure, then Blender's view transform (AgX + look) from a baked 3D LUT strip
	FabricSheen,        // DefaultLit textured master + Cycles microfibre sheen as an energy-conserving view-dependent layer
	FrostedPanePT,      // path-tracer twin of the frosted window: masked TwoSidedFoliage (Lambertian transmission), camera/glossy rays only
	Principled,         // Blender Principled BSDF from materials.json: every input Factor x dot(Tex, Mask), no static switches;
	                    // blend mode / two-sided / shading model (ClearCoat, TwoSidedFoliage, Subsurface) per instance override
	CatFurCards,        // alpha-cut fur cards on a cat: masked + temporal dither, TwoSidedFoliage (light through), coat normal on both faces,
	                    // colour = strand atlas x vertex colour (the coat under the card), no shadow casting
	CatFurStrands,      // strand fur (Groom): Hair shading model, colour = the groom's per-vertex colour x tint, saturation / gain
	CatFurDenoise,      // post-process before DOF / TSR: depth-aware 5x5 blur on the fur pixels only (groom custom depth)
	CatFurShell         // shell fur (tools/cats/shells.py): masked layers, strands drawn from the root position in UV1/UV2,
	                    // coat colour darker at the root, paler at the tip; solid lower layers where the strands get sub-pixel
};

UCLASS()
class CATSIMULATOREDITOR_API UCatEditorLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()
public:
	/** Creates (or rebuilds in place) a master material at e.g. /Game/Materials/M_WindowGlass_Clear. */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static UMaterial* BuildMasterMaterial(ECatMasterMaterial Kind, const FString& AssetPath, UMaterialParameterCollection* CatWorldMPC = nullptr);

	/** Material instance of Parent that copies base colour / normal / roughness from an imported (glTF) material. */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static UMaterialInstanceConstant* MakeInstanceFrom(UMaterialInterface* Source, UMaterialInterface* Parent, const FString& AssetPath);

	/** Instance overrides of the parent's blend mode (EBlendMode value), two-sidedness, shading model
	 *  (EMaterialShadingModel value) and opacity mask clip value. */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static void SetInstanceOverrides(UMaterialInstanceConstant* MI, int32 BlendMode, bool bTwoSided, int32 ShadingModel, float OpacityMaskClip = 0.5f);

	/** Best-effort base colour texture / factor of an imported material (glTF MI parameters or used textures). */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static UTexture* FindBaseColorTexture(UMaterialInterface* Source, FLinearColor& OutFactor);

	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static UMaterialParameterCollection* BuildCatWorldMPC(const FString& AssetPath);

	/** Spawns a volume of the given class with a box brush (PostProcess, Audio, NavMeshBounds, LightmassImportance...). */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static AVolume* SpawnBoxVolume(TSubclassOf<AVolume> VolumeClass, FVector Center, FVector Extent, const FString& Label);

	/**
	 * CTF_UseComplexAsSimple on a static mesh's body setup. Also enables collision on every LOD0 section,
	 * forces LODForCollision 0 and re-cooks; returns a short description of the resulting collision state.
	 */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static FString SetComplexAsSimple(UStaticMesh* Mesh, bool bEnable);

	/**
	 * Replace the simple collision of a mesh with up to MaxHulls convex hulls (V-HACD) or one bounds box.
	 * Sections whose material slot name contains one of ExcludeMaterialKeywords (case-insensitive, e.g. trailing
	 * foliage on a potted plant) are left out of the hulls and the box, as long as another section remains.
	 * Works in commandlets (does not depend on UStaticMeshEditorSubsystem). Returns the element counts.
	 */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static FString SetSimpleCollision(UStaticMesh* Mesh, bool bConvex, int32 MaxHulls, const TArray<FString>& ExcludeMaterialKeywords);

	/** Creates/updates DA_<Cat> with mesh, the 27 clips (matched by ECatClip name) and the built-in personality. */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static UCatProfileDataAsset* BuildCatProfile(ECatId Cat, const FString& AssetPath, USkeletalMesh* Mesh, const TArray<UAnimSequence*>& Anims, const FString& AnimationFolder);

	/** Builds (or rebuilds in place) a Groom asset at AssetPath from a .fur file written by tools/cats/groom.py
	 *  (curves already in the skeletal mesh's space, cm; per-vertex width and colour, per-curve root UV and clump):
	 *  one hair group, strands geometry, skinned binding, no simulation, ray-tracing geometry on (path tracer and
	 *  ray-traced shadows see the hair), Material on the group. Returns null (and logs) on a bad file. */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static UGroomAsset* ImportCatFur(const FString& FurFile, const FString& AssetPath, UMaterialInterface* Material);

	/** Creates (or replaces) the binding of Groom to Mesh at AssetPath and builds it (each root to its triangle). */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static UGroomBindingAsset* BindCatFur(UGroomAsset* Groom, USkeletalMesh* Mesh, const FString& AssetPath);

	/** Reference-pose component-space bone location (cm). */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static FVector GetRefPoseBoneLocation(USkeletalMesh* Mesh, FName Bone);

	/** Shadow casting and ray-tracing visibility of the skeletal mesh sections that use material slot SlotIndex (every
	 *  LOD); rebuilds the mesh. Fur shells: 16 masked layers in every shadow pass for a shadow the coat under them
	 *  already casts, and in the ray-tracing scene (rebuilt every frame for a skinned mesh, every Lumen ray into the cat
	 *  testing all layers: ~3 ms measured). Returns the number of sections changed. */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static int32 SetSkeletalSlotFlags(USkeletalMesh* Mesh, int32 SlotIndex, bool bCastShadow, bool bVisibleInRayTracing);

	/** Imported bounds of a skeletal mesh (min/max, cm). */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static void GetSkeletalMeshBounds(USkeletalMesh* Mesh, FVector& OutMin, FVector& OutMax);

	/** Save every dirty package (content only). */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static bool SaveAllDirty();

	/**
	 * Shadow casting / distance-field participation of the LOD0 sections that use the given material slots
	 * (e.g. pool water: Cycles' water lets shadow rays through, so its surface must not shadow the pool floor).
	 * Sections stay visible in ray tracing. Rebuilds the mesh if anything changed; returns the number of sections changed.
	 */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static int32 SetMaterialSectionsCastShadow(UStaticMesh* Mesh, const TArray<int32>& MaterialIndices, bool bCastShadow);

	/**
	 * Sets the Lumen card budget (BuildSettings.MaxLumenMeshCards, engine maximum 32) of every source LOD and rebuilds
	 * the mesh if it changed. Returns true when the mesh was rebuilt. Works in commandlets, where the static mesh
	 * editor subsystem is unavailable.
	 */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static bool SetMaxLumenMeshCards(UStaticMesh* Mesh, int32 Cards);

	/**
	 * UStaticMesh::SetMaterial for several slots at once (Materials[i] goes to slot MaterialIndices[i]), with a
	 * single rebuild. SetMaterial rebuilds the whole mesh (Nanite, distance field, Lumen cards) on every call, and
	 * each build leaves memory behind in the editor process until it exits. No undo transaction. Returns the
	 * number of slots set.
	 */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static int32 SetMaterials(UStaticMesh* Mesh, const TArray<int32>& MaterialIndices, const TArray<UMaterialInterface*>& Materials);

	/** Replaces Mesh's LODs 1.. with LOD 0 of each of Lods (hand-made simpler versions, e.g. the far grass patches),
	 *  every section drawn with material slot 0, switching at ScreenSizes (one per LOD including LOD 0). Rebuilds
	 *  the mesh. Returns the LOD count, or -1. (Works in the commandlet, where StaticMeshEditorSubsystem is absent.) */
	UFUNCTION(BlueprintCallable, Category = "CatSim|Editor")
	static int32 SetMeshLods(UStaticMesh* Mesh, const TArray<UStaticMesh*>& Lods, const TArray<float>& ScreenSizes);
};
