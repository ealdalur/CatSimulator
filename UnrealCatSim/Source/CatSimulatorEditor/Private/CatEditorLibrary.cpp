#include "CatEditorLibrary.h"

#include "ActorFactories/ActorFactory.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Builders/CubeBuilder.h"
#include "Editor.h"
#include "FileHelpers.h"
#include "GameFramework/Volume.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionEyeAdaptation.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionObjectPositionWS.h"
#include "Materials/MaterialExpressionPerInstanceCustomData.h"
#include "Materials/MaterialExpressionPerInstanceRandom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionStaticSwitchParameter.h"
#include "Materials/MaterialExpressionSingleLayerWaterMaterialOutput.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionTextureSampleParameterCube.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionPixelNormalWS.h"
#include "Materials/MaterialExpressionPathTracingQualitySwitch.h"
#include "Materials/MaterialExpressionPathTracingRayTypeSwitch.h"
#include "Materials/MaterialExpressionRayTracingQualitySwitch.h"
#include "Materials/MaterialExpressionShadowReplace.h"
#include "Materials/MaterialExpressionTwoSidedSign.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionHairAttributes.h"
#include "GroomAsset.h"
#include "GroomBindingAsset.h"
#include "GroomBlueprintLibrary.h"
#include "GroomImportOptions.h"
#include "HairDescription.h"
#include "HairStrandsImporter.h"
#include "Misc/FileHelper.h"
#include "Engine/TextureCube.h"
#include "Materials/MaterialExpressionThinTranslucentMaterialOutput.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Animation/AnimSequence.h"
#include "ReferenceSkeleton.h"
#include "CatProfileDataAsset.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "PhysicsEngine/BodySetup.h"
#include "ConvexDecompTool.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "Misc/PackageName.h"

DEFINE_LOG_CATEGORY_STATIC(LogCatEditor, Log, All);

namespace
{
	// The shell fur's GBuffer tag: M_CatFurShell writes the cloth amount CatFurTag / 255 (CustomData.a is 8 bit), which no
	// other material uses, and M_CatFurDenoise filters exactly those pixels.
	constexpr float CatFurTag = 153.f;

	template <class T>
	T* NewExpr(UMaterial* M, int32 X, int32 Y)
	{
		return Cast<T>(UMaterialEditingLibrary::CreateMaterialExpression(M, T::StaticClass(), X, Y));
	}

	UMaterialExpressionConstant* Scalar(UMaterial* M, float V, int32 X, int32 Y)
	{
		UMaterialExpressionConstant* E = NewExpr<UMaterialExpressionConstant>(M, X, Y);
		E->R = V;
		return E;
	}

	UMaterialExpressionConstant3Vector* Color(UMaterial* M, const FLinearColor& C, int32 X, int32 Y)
	{
		UMaterialExpressionConstant3Vector* E = NewExpr<UMaterialExpressionConstant3Vector>(M, X, Y);
		E->Constant = C;
		return E;
	}

	UMaterialExpressionScalarParameter* ScalarParam(UMaterial* M, FName Name, float V, int32 X, int32 Y)
	{
		UMaterialExpressionScalarParameter* E = NewExpr<UMaterialExpressionScalarParameter>(M, X, Y);
		E->ParameterName = Name;
		E->DefaultValue = V;
		return E;
	}

	UMaterialExpressionVectorParameter* VectorParam(UMaterial* M, FName Name, const FLinearColor& V, int32 X, int32 Y)
	{
		UMaterialExpressionVectorParameter* E = NewExpr<UMaterialExpressionVectorParameter>(M, X, Y);
		E->ParameterName = Name;
		E->DefaultValue = V;
		return E;
	}

	UMaterialExpressionTextureSampleParameter2D* TexParam(UMaterial* M, FName Name, bool bNormal, int32 X, int32 Y)
	{
		UMaterialExpressionTextureSampleParameter2D* E = NewExpr<UMaterialExpressionTextureSampleParameter2D>(M, X, Y);
		E->ParameterName = Name;
		if (bNormal)
		{
			E->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineMaterials/FlatNormal.FlatNormal"));
			E->SamplerType = SAMPLERTYPE_Normal;
		}
		else
		{
			E->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
			E->SamplerType = SAMPLERTYPE_Color;
		}
		return E;
	}

	UMaterialExpressionMultiply* Mul(UMaterial* M, UMaterialExpression* A, UMaterialExpression* B, int32 X, int32 Y)
	{
		UMaterialExpressionMultiply* E = NewExpr<UMaterialExpressionMultiply>(M, X, Y);
		E->A.Connect(0, A);
		E->B.Connect(0, B);
		return E;
	}

	UMaterialExpressionCustom* Custom(UMaterial* M, const FString& Code, ECustomMaterialOutputType Out, const TArray<TPair<FName, UMaterialExpression*>>& Inputs, int32 X, int32 Y)
	{
		UMaterialExpressionCustom* E = NewExpr<UMaterialExpressionCustom>(M, X, Y);
		E->Code = Code;
		E->OutputType = Out;
		E->Inputs.Reset();
		for (const TPair<FName, UMaterialExpression*>& In : Inputs)
		{
			FCustomInput CI;
			CI.InputName = In.Key;
			CI.Input.Connect(0, In.Value);
			E->Inputs.Add(CI);
		}
		return E;
	}

	/** A Custom node input wired to a named output of its expression ("A" of a texture sample or vector parameter:
	 *  output 0 of those is RGB only, so a float4 dot product on it never sees the alpha channel). */
	void WireOutput(UMaterialExpressionCustom* E, int32 Input, const TCHAR* OutputName)
	{
		FExpressionInput& In = E->Inputs[Input].Input;
		const TArray<FExpressionOutput>& Outs = In.Expression->GetOutputs();
		const int32 Idx = Outs.IndexOfByPredicate([OutputName](const FExpressionOutput& O) { return O.OutputName == FName(OutputName); });
		check(Idx != INDEX_NONE);
		In.Connect(Idx, In.Expression);
	}

	/** F * dot(T, K) over all four channels: the RGB outputs of the texture and the mask, plus their A outputs. */
	UMaterialExpressionCustom* MaskedDot(UMaterial* M, const TCHAR* Code, UMaterialExpression* Tex, UMaterialExpression* Mask,
		const TArray<TPair<FName, UMaterialExpression*>>& More, int32 X, int32 Y)
	{
		TArray<TPair<FName, UMaterialExpression*>> Inputs = { { TEXT("T"), Tex }, { TEXT("TA"), Tex }, { TEXT("K"), Mask }, { TEXT("KA"), Mask } };
		Inputs.Append(More);
		UMaterialExpressionCustom* E = Custom(M, Code, CMOT_Float1, Inputs, X, Y);
		WireOutput(E, 1, TEXT("A"));
		WireOutput(E, 3, TEXT("A"));
		return E;
	}

	UMaterialExpressionCollectionParameter* MpcParam(UMaterial* M, UMaterialParameterCollection* MPC, FName Name, int32 X, int32 Y)
	{
		UMaterialExpressionCollectionParameter* E = NewExpr<UMaterialExpressionCollectionParameter>(M, X, Y);
		E->Collection = MPC;
		E->ParameterName = Name;
		E->ParameterId = MPC ? MPC->GetParameterId(Name) : FGuid();
		return E;
	}

	void Connect(UMaterialExpression* E, EMaterialProperty P, const FString& Output = FString())
	{
		UMaterialEditingLibrary::ConnectMaterialProperty(E, Output, P);
	}

	UPackage* MakePackage(const FString& AssetPath, FString& OutName)
	{
		OutName = FPackageName::GetShortName(AssetPath);
		UPackage* Pkg = CreatePackage(*AssetPath);
		Pkg->FullyLoad();
		return Pkg;
	}

	/** A persistent solid-colour texture (4x4), e.g. the linear white default of the Principled master's data inputs:
	 *  the engine's white square is sRGB, which a LinearColor sampler rejects. */
	UTexture2D* SolidTexture(const FString& AssetPath, const FColor& C, bool bSRGB)
	{
		FString Name;
		UPackage* Pkg = MakePackage(AssetPath, Name);
		UTexture2D* T = FindObject<UTexture2D>(Pkg, *Name);
		if (!T)
		{
			T = NewObject<UTexture2D>(Pkg, *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(T);
		}
		T->PreEditChange(nullptr);
		TArray<FColor> Px;
		Px.Init(C, 16);
		T->Source.Init(4, 4, 1, 1, TSF_BGRA8, reinterpret_cast<const uint8*>(Px.GetData()));
		T->SRGB = bSRGB;
		T->CompressionSettings = TC_Default;
		T->MipGenSettings = TMGS_NoMipmaps;
		T->PostEditChange();
		T->MarkPackageDirty();
		return T;
	}

	/** Factor * dot(Tex, Mask): a scalar Principled input that is a constant (Tex = white, Mask = R) or one channel /
	 *  the colour-to-float luminance (Mask 0.2126, 0.7152, 0.0722) of a linear data texture. */
	UMaterialExpression* MaskedScalar(UMaterial* M, UTexture2D* LinearWhite, const FString& Prefix, float DefaultV, int32 X, int32 Y)
	{
		UMaterialExpressionTextureSampleParameter2D* Tex = NewExpr<UMaterialExpressionTextureSampleParameter2D>(M, X - 420, Y);
		Tex->ParameterName = FName(Prefix + TEXT("Tex"));
		Tex->Texture = LinearWhite;
		Tex->SamplerType = SAMPLERTYPE_LinearColor;
		// Offset 1 with a negated Mask = 1 - channel (a cut-out whose Transparent BSDF is the Mix's second input)
		return MaskedDot(M, TEXT("return F * (O + dot(T, K) + TA * KA);"), Tex,
			VectorParam(M, FName(Prefix + TEXT("Mask")), FLinearColor(1.f, 0.f, 0.f, 0.f), X - 420, Y + 100), {
			{ TEXT("O"), ScalarParam(M, FName(Prefix + TEXT("Offset")), 0.f, X - 420, Y + 220) },
			{ TEXT("F"), ScalarParam(M, FName(Prefix), DefaultV, X - 420, Y + 160) } }, X, Y);
	}

	/** Standard textured inputs: BaseColorTex * BaseColorTint, NormalTex, Roughness. Returns the base colour node. */
	UMaterialExpression* TexturedInputs(UMaterial* M, float DefaultRoughness, float DefaultSpecular, bool bConnectSpecular = true)
	{
		UMaterialExpressionTextureSampleParameter2D* BaseTex = TexParam(M, TEXT("BaseColorTex"), false, -900, -200);
		UMaterialExpressionVectorParameter* Tint = VectorParam(M, TEXT("BaseColorTint"), FLinearColor::White, -900, 60);
		UMaterialExpressionMultiply* Base = Mul(M, BaseTex, Tint, -560, -120);
		Connect(Base, MP_BaseColor);
		UMaterialExpressionTextureSampleParameter2D* NormTex = TexParam(M, TEXT("NormalTex"), true, -900, 300);
		// glTF normalTexture.scale (Blender Normal Map strength; most of the blend sits at 0.1-0.6): xy * scale
		Connect(Custom(M, TEXT("return float3(N.xy * S, N.z);"), CMOT_Float3,
			{ { TEXT("N"), NormTex }, { TEXT("S"), ScalarParam(M, TEXT("NormalScale"), 1.f, -900, 380) } }, -600, 320), MP_Normal);
		// Roughness = (UseRoughnessTex ? RoughnessTex.G : 1) * Roughness. The switch keeps the linear
		// texture out of the compiled shader for sources that have no roughness map.
		UMaterialExpressionScalarParameter* RoughS = ScalarParam(M, TEXT("Roughness"), DefaultRoughness, -900, 520);
		UMaterialExpressionTextureSampleParameter2D* RoughTex = NewExpr<UMaterialExpressionTextureSampleParameter2D>(M, -1200, 420);
		RoughTex->ParameterName = TEXT("RoughnessTex");
		RoughTex->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineMaterials/BaseFlattenLinearColor.BaseFlattenLinearColor"));
		RoughTex->SamplerType = SAMPLERTYPE_LinearColor;
		// channel from RoughnessMask (materials.json binding); the default G is the glTF metallicRoughness layout
		UMaterialExpression* RoughMul = MaskedDot(M, TEXT("return F * (dot(T, K) + TA * KA);"), RoughTex,
			VectorParam(M, TEXT("RoughnessMask"), FLinearColor(0.f, 1.f, 0.f, 0.f), -1200, 560), { { TEXT("F"), RoughS } }, -800, 420);
		UMaterialExpressionStaticSwitchParameter* UseRough = NewExpr<UMaterialExpressionStaticSwitchParameter>(M, -560, 420);
		UseRough->ParameterName = TEXT("UseRoughnessTex");
		UseRough->DefaultValue = false;
		UseRough->A.Connect(0, RoughMul);
		UseRough->B.Connect(0, RoughS);
		Connect(UseRough, MP_Roughness);
		if (bConnectSpecular)
		{
			Connect(ScalarParam(M, TEXT("Specular"), DefaultSpecular, -560, 280), MP_Specular);
		}
		return Base;
	}
}

UMaterial* UCatEditorLibrary::BuildMasterMaterial(ECatMasterMaterial Kind, const FString& AssetPath, UMaterialParameterCollection* MPC)
{
	FString Name;
	UPackage* Pkg = MakePackage(AssetPath, Name);
	UMaterial* M = FindObject<UMaterial>(Pkg, *Name);
	if (!M)
	{
		M = NewObject<UMaterial>(Pkg, *Name, RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(M);
	}
	M->PreEditChange(nullptr);
	UMaterialEditingLibrary::DeleteAllMaterialExpressions(M);
	M->BlendMode = BLEND_Opaque;
	M->TwoSided = false;
	M->SetShadingModel(MSM_DefaultLit);
	M->TranslucencyLightingMode = TLM_VolumetricNonDirectional;

	switch (Kind)
	{
	case ECatMasterMaterial::WindowGlassClear:
	case ECatMasterMaterial::GlassFrosted:
	{
		const bool bFrosted = Kind == ECatMasterMaterial::GlassFrosted;
		M->BlendMode = BLEND_Translucent;
		M->SetShadingModel(MSM_ThinTranslucent);
		M->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
		M->TwoSided = true;
		// Thin panes: no net refraction. Raster RM_IndexOfRefraction treats the pane as a thick solid and shifts the
		// scene behind it (doubled mullions, interior "mirrored" into windows, odd car windows in Mode 2). The IOR
		// pin stays connected for the path tracer's thin-slab Fresnel.
		M->RefractionMethod = RM_None;
		// Two optical models behind a PathTracingQualitySwitch:
		//  * Path tracer (Mode 1): ThinTranslucent proper - BaseColor/Opacity/Specular + TransmittanceColor.
		//  * Everything else (Mode 2 = Lumen ray-traced translucency, r.RayTracedTranslucency.Allowed): without
		//    Substrate that path ignores IOR and TransmittanceColor and treats each hit as a blend - it passes
		//    (1 - Opacity) of what is behind and adds Opacity * (diffuse + specular lighting + reflection ray). With the
		//    raster recipe (Opacity 0.06) glass lost 94% of its reflection (black house windows, invisible globes).
		//    Physical glass in that model: Opacity = F + (1 - F) * absorption, Metallic 1 and BaseColor = F / Opacity,
		//    so each face reflects Fresnel F (Schlick, F0 0.04), transmits (1 - F) * T and has no diffuse to glow.
		//    Hue of the transmittance is lost (luminance only) - the cost of the non-Substrate path.
		UMaterialExpressionVectorParameter* BaseP = VectorParam(M, TEXT("BaseColor"), bFrosted ? FLinearColor(0.85f, 0.87f, 0.87f) : FLinearColor(0.02f, 0.02f, 0.02f), -900, -300);
		UMaterialExpressionScalarParameter* OpacityP = ScalarParam(M, TEXT("Opacity"), bFrosted ? 0.08f : 0.06f, -900, 160);
		UMaterialExpressionVectorParameter* TransP = VectorParam(M, TEXT("TransmittanceColor"), bFrosted ? FLinearColor(0.88f, 0.90f, 0.90f) : FLinearColor(0.95f, 0.97f, 0.96f), -900, 400);
		UMaterialExpressionCameraVectorWS* CamV = NewExpr<UMaterialExpressionCameraVectorWS>(M, -1300, 0);
		UMaterialExpressionPixelNormalWS* Nrm = NewExpr<UMaterialExpressionPixelNormalWS>(M, -1300, 80);
		const FString FresnelCode = TEXT("float c = saturate(abs(dot(normalize(N), normalize(V))));\nfloat F = 0.04 + 0.96 * pow(1 - c, 5);\n");
		UMaterialExpressionCustom* LumenOpacity;
		UMaterialExpressionCustom* LumenBase;
		if (bFrosted)
		{
			// Frosted panes scatter what passes through (Cycles: rough transmission + 42% Translucent BSDF), so from
			// indoors they read as a bright white sheet. Neither renderer here transmits diffusely (non-Substrate
			// ray-traced translucency cannot blur; the path tracer's thin glass has no translucent lobe) - see the
			// DaylightGlow emissive below. Lumen: mostly covered white pane, Fresnel-weighted toward 1.
			LumenOpacity = Custom(M, FresnelCode + TEXT("return lerp(K, 1.0, F);"), CMOT_Float1,
				{ { TEXT("N"), Nrm }, { TEXT("V"), CamV }, { TEXT("K"), ScalarParam(M, TEXT("LumenFrostCoverage"), 0.85f, -1300, 200) } }, -600, 120);
			LumenBase = Custom(M, TEXT("return B;"), CMOT_Float3, { { TEXT("B"), BaseP } }, -600, -300);
		}
		else
		{
			LumenOpacity = Custom(M, FresnelCode + TEXT("float a = 1 - saturate(dot(T, float3(0.2126, 0.7152, 0.0722)));\nreturn saturate(F + (1 - F) * a);"), CMOT_Float1,
				{ { TEXT("N"), Nrm }, { TEXT("V"), CamV }, { TEXT("T"), TransP } }, -600, 120);
			LumenBase = Custom(M, FresnelCode + TEXT("return (F / max(O, 1e-3)).xxx;"), CMOT_Float3,
				{ { TEXT("N"), Nrm }, { TEXT("V"), CamV }, { TEXT("O"), LumenOpacity } }, -600, -300);
		}
		auto PTSwitch = [M](UMaterialExpression* Lumen, UMaterialExpression* PT, int32 Y)
		{
			UMaterialExpressionPathTracingQualitySwitch* S = NewExpr<UMaterialExpressionPathTracingQualitySwitch>(M, -250, Y);
			S->Normal.Connect(0, Lumen);
			S->PathTraced.Connect(0, PT);
			return S;
		};
		Connect(PTSwitch(LumenBase, BaseP, -300), MP_BaseColor);
		Connect(PTSwitch(Scalar(M, bFrosted ? 0.f : 1.f, -600, -80), Scalar(M, 0.f, -600, -40), -80), MP_Metallic);
		// F0 0.04 (IOR 1.5) per face: the blend's panes and shelves are closed slabs (758 of 776 window objects), so
		// both interfaces are drawn. 0.9 (F0 0.072) doubled every glass reflection (glowing shelves in dark rooms).
		UMaterialExpressionScalarParameter* RoughP = ScalarParam(M, TEXT("Roughness"), bFrosted ? 0.38f : 0.02f, -900, 80);
		UMaterialExpression* FrostPTOpacity = nullptr;
		// Cycles' light-path glass (exporter manifest "light_path_transparent"): the blend's windows, frosted panes,
		// shower glass and shelves switch to a plain Transparent BSDF for shadow rays and diffuse-bounce rays, so
		// sunlight and bounce light cross each face at ~0.98 with no Fresnel loss. The physical pane here passes
		// (1 - Opacity) * (1 - F) * T per face, ~0.75 through a closed 6 mm slab (-0.4 EV in every sunlit room).
		// Path tracer only (Lumen's GI and card shadows skip translucent geometry anyway): those ray types see
		// Opacity 0, Specular 0, Roughness 0 and LightPathTransparentColor when the instance flags are set.
		UMaterialExpressionScalarParameter* LPShadow = ScalarParam(M, TEXT("LightPathShadowTransparent"), 0.f, -1300, 900);
		UMaterialExpressionScalarParameter* LPDiffuse = ScalarParam(M, TEXT("LightPathDiffuseTransparent"), 0.f, -1300, 960);
		UMaterialExpressionVectorParameter* LPColor = VectorParam(M, TEXT("LightPathTransparentColor"), FLinearColor::White, -1300, 1020);
		auto Pick = [M](UMaterialExpression* Phys, UMaterialExpression* Pass, UMaterialExpression* Flag, ECustomMaterialOutputType T, int32 Y)
		{
			return Custom(M, TEXT("return lerp(A, B, saturate(S));"), T, { { TEXT("A"), Phys }, { TEXT("B"), Pass }, { TEXT("S"), Flag } }, -800, Y);
		};
		auto RayType3 = [M](UMaterialExpression* Camera, UMaterialExpression* Diffuse, UMaterialExpression* Shadow, int32 Y)
		{
			UMaterialExpressionPathTracingRayTypeSwitch* R = NewExpr<UMaterialExpressionPathTracingRayTypeSwitch>(M, -420, Y);
			R->Main.Connect(0, Camera);
			R->IndirectSpecular.Connect(0, Camera);
			R->IndirectDiffuse.Connect(0, Diffuse);
			R->IndirectVolume.Connect(0, Diffuse);
			R->Shadow.Connect(0, Shadow);
			return R;
		};
		auto LightPath = [&](UMaterialExpression* Camera, UMaterialExpression* Bounce, UMaterialExpression* Pass, ECustomMaterialOutputType T, int32 Y)
		{
			return RayType3(Camera, Pick(Bounce, Pass, LPDiffuse, T, Y), Pick(Bounce, Pass, LPShadow, T, Y + 40), Y);
		};
		UMaterialExpression* Zero = Scalar(M, 0.f, -1000, 1080);
		UMaterialExpression* SpecV = Scalar(M, 0.5f, -1000, 0);
		Connect(LightPath(SpecV, SpecV, Zero, CMOT_Float1, 0), MP_Specular);
		if (bFrosted)
		{
			// Path tracer: thin-glass transmission roughness is R * sqrt(1 - 1/IOR) = 0.58 R, so a high R widens it.
			UMaterialExpression* FrostRough = PTSwitch(RoughP, ScalarParam(M, TEXT("PathTracerFrostRoughness"), 0.9f, -900, 40), 80);
			Connect(LightPath(FrostRough, FrostRough, Zero, CMOT_Float1, 80), MP_Roughness);
			// Daylight through frosted exterior panes. Cycles' Translucent BSDF turns the outside irradiance (sun +
			// sky + ground) into a diffuse glow seen from indoors; the lighting here is static, so that radiance is
			// supplied as an emissive measured from the Cycles reference (DaylightGlow, UE luminance; 0 = off, the
			// master default - only the Glass_Frosted window instance sets it). It is emitted only when the view runs
			// outward (away from HouseCenter), so the panes do not glow when seen from the street.
			UMaterialExpressionWorldPosition* WP = NewExpr<UMaterialExpressionWorldPosition>(M, -1300, 640);
			// Path tracer: camera and glossy rays see the window instance's opaque glowing sheet (Opacity 1 there);
			// diffuse-bounce and shadow rays see the plain pane (PathTracerTransmitOpacity), so real daylight
			// enters the room and the glow does not light it a second time. Main is also the non-path-traced input.
			auto RayType = [M](UMaterialExpression* Camera, UMaterialExpression* Bounce, int32 Y)
			{
				UMaterialExpressionPathTracingRayTypeSwitch* R = NewExpr<UMaterialExpressionPathTracingRayTypeSwitch>(M, -420, Y);
				R->Main.Connect(0, Camera);
				R->IndirectSpecular.Connect(0, Camera);
				R->IndirectDiffuse.Connect(0, Bounce);
				R->Shadow.Connect(0, Bounce);
				R->IndirectVolume.Connect(0, Bounce);
				return R;
			};
			FrostPTOpacity = LightPath(OpacityP, ScalarParam(M, TEXT("PathTracerTransmitOpacity"), 0.08f, -900, 200), Zero, CMOT_Float1, 200);
			Connect(RayType(Custom(M, TEXT("float2 o = P.xy - C.xy;\nfloat lo = length(o);\nfloat2 d = -V.xy;\nfloat ld = length(d);\n")
				TEXT("float look = (lo > 1 && ld > 1e-3) ? dot(o / lo, d / ld) : 0;\nreturn G * saturate(look * 4.0) * W;"), CMOT_Float3,
				{ { TEXT("P"), WP }, { TEXT("V"), CamV }, { TEXT("C"), VectorParam(M, TEXT("HouseCenter"), FLinearColor(610.f, -708.f, 0.f), -1300, 720) },
				  { TEXT("G"), ScalarParam(M, TEXT("DaylightGlow"), 0.f, -1300, 800) }, { TEXT("W"), BaseP } }, -600, 680), Scalar(M, 0.f, -600, 760), 700), MP_EmissiveColor);
		}
		else
		{
			Connect(LightPath(RoughP, RoughP, Zero, CMOT_Float1, 80), MP_Roughness);
		}
		UMaterialExpression* PTOpacity = FrostPTOpacity ? FrostPTOpacity : LightPath(OpacityP, OpacityP, Zero, CMOT_Float1, 200);
		Connect(PTSwitch(LumenOpacity, PTOpacity, 160), MP_Opacity);
		Connect(ScalarParam(M, TEXT("IOR"), 1.5f, -500, 240), MP_Refraction);
		UMaterialExpressionThinTranslucentMaterialOutput* Out = NewExpr<UMaterialExpressionThinTranslucentMaterialOutput>(M, 0, 400);
		Out->TransmittanceColor.Connect(0, LightPath(TransP, TransP, LPColor, CMOT_Float3, 440));
		break;
	}
	case ECatMasterMaterial::PoolWater:
	{
		M->SetShadingModel(MSM_SingleLayerWater);
		// The ripple normal below is built in world space (WP.xy, Z up). The water meshes carry no meaningful UVs,
		// so a tangent-space interpretation produced per-triangle "strips" across the pool.
		M->bTangentSpaceNormal = false;
		// Cycles' Pool_Water lets shadow rays through (Light Path "Is Shadow Ray" -> Transparent). The mesh sections
		// already skip raster shadows (SetMaterialSectionsCastShadow); ray-traced shadows (Mode 2) need the material flag,
		// otherwise the surface shadows the pool floor and the water shows nothing but its reflection.
		M->bCastRayTracedShadows = false;
		Connect(VectorParam(M, TEXT("BaseColor"), FLinearColor(0.f, 0.f, 0.f), -500, -200), MP_BaseColor);
		Connect(Scalar(M, 0.f, -500, -120), MP_Metallic);
		Connect(Scalar(M, 0.255f, -500, -60), MP_Specular);
		Connect(ScalarParam(M, TEXT("Roughness"), 0.03f, -500, 0), MP_Roughness);
		// SLW Opacity is "surface material coverage over water" (foam): the raster path scales the whole water term
		// (transmitted floor + in-scattering) by 1 - Opacity, and the unconnected default is 1, which left Mode 2 with
		// nothing but the black base layer's reflection. The path tracer treats SLW as a medium and ignores it.
		Connect(Scalar(M, 0.f, -500, 60), MP_Opacity);
		UMaterialExpressionWorldPosition* WP = NewExpr<UMaterialExpressionWorldPosition>(M, -1100, 100);
		UMaterialExpressionTime* Time = NewExpr<UMaterialExpressionTime>(M, -1100, 200);
		UMaterialExpressionScalarParameter* Amp = ScalarParam(M, TEXT("RippleStrength"), 0.035f, -1100, 300);
		const FString Ripple = TEXT(
			"float2 p = WP.xy * 0.01;\n"
			"float2 g = float2(0,0);\n"
			"const float2 d0 = float2(0.86, 0.50), d1 = float2(-0.42, 0.91), d2 = float2(0.23, -0.97), d3 = float2(-0.79, -0.61);\n"
			"g += d0 * 1.9 * cos(dot(p, d0) * 1.9 + T * 1.10);\n"
			"g += d1 * 3.1 * cos(dot(p, d1) * 3.1 + T * 1.45) * 0.6;\n"
			"g += d2 * 5.3 * cos(dot(p, d2) * 5.3 + T * 2.10) * 0.35;\n"
			"g += d3 * 8.7 * cos(dot(p, d3) * 8.7 + T * 2.70) * 0.2;\n"
			"return normalize(float3(-g * A, 1.0));");
		Connect(Custom(M, Ripple, CMOT_Float3, { { TEXT("WP"), WP }, { TEXT("T"), Time }, { TEXT("A"), Amp } }, -700, 150), MP_Normal);
		UMaterialExpressionSingleLayerWaterMaterialOutput* Out = NewExpr<UMaterialExpressionSingleLayerWaterMaterialOutput>(M, 0, 400);
		// Coefficients are per centimetre (SLW multiplies by world-unit distance). Cycles' Pool_Water volume is pure
		// absorption: (1 - Color) * Density = (1 - (0.0103, 0.7157, 0.8228)) * 0.85 per metre.
		Out->ScatteringCoefficients.Connect(0, VectorParam(M, TEXT("Scattering"), FLinearColor(0.00002f, 0.00006f, 0.00007f), -500, 300));
		Out->AbsorptionCoefficients.Connect(0, VectorParam(M, TEXT("Absorption"), FLinearColor(0.00841f, 0.00242f, 0.00151f), -500, 400));
		Out->PhaseG.Connect(0, Scalar(M, 0.2f, -500, 500));
		Out->ColorScaleBehindWater.Connect(0, Scalar(M, 1.f, -500, 580));
		break;
	}
	case ECatMasterMaterial::FoliageCurtain:
	{
		M->SetShadingModel(MSM_TwoSidedFoliage);
		M->TwoSided = true;
		UMaterialExpression* Base = TexturedInputs(M, 0.6f, 0.4f, false);
		// Camera / glossy rays (Cycles): Mix(TranslucentWeight, Principled, Translucent), both coloured by the print.
		// TwoSidedFoliage is the same pair of lobes: Lambertian diffuse = BaseColor, Lambertian transmission =
		// SubsurfaceColor, so the print splits into (1 - w) reflection and w transmission; the Principled's specular
		// carries the (1 - w) weight too. w comes from the exporter (light_path_transparent.translucent_weight).
		UMaterialExpression* TW = ScalarParam(M, TEXT("TranslucentWeight"), 0.4f, -1100, 460);
		UMaterialExpression* RW = Custom(M, TEXT("return 1.0 - T;"), CMOT_Float1, { { TEXT("T"), TW } }, -900, 460);
		UMaterialExpression* LPT = ScalarParam(M, TEXT("LightPathTransparent"), 0.f, -1100, 780);
		// Cycles light path (exporter "light_path_transparent"): shadow and diffuse-bounce rays see a pure Transparent
		// BSDF (0.74): 74% of the light crosses the curtain, the rest is absorbed - the fabric never reflects or
		// transmits bounce light. Path tracer: those rays are cut out with probability LightPathTransparent on a
		// 1.5 mm world-space hash (an unbiased stochastic 0.74 filter), and the bounce rays that do hit the
		// remaining 26% see a black surface (absorbed). Main (raster, Lumen, shadow maps) is the plain fabric;
		// LightPathTransparent 0 = an ordinary opaque curtain for every ray type.
		UMaterialExpression* Keep = Custom(M, TEXT("return T > 0.0 ? 0.0 : 1.0;"), CMOT_Float1, { { TEXT("T"), LPT } }, -900, 860);
		auto LitByCameraRaysOnly = [&](UMaterialExpression* X, int32 Y) -> UMaterialExpression*
		{
			UMaterialExpression* Absorbed = Mul(M, X, Keep, -420, Y + 40);
			UMaterialExpressionPathTracingRayTypeSwitch* S = NewExpr<UMaterialExpressionPathTracingRayTypeSwitch>(M, -260, Y);
			S->Main.Connect(0, X);
			S->IndirectSpecular.Connect(0, X);
			S->IndirectDiffuse.Connect(0, Absorbed);
			S->IndirectVolume.Connect(0, Absorbed);
			return S;
		};
		Connect(LitByCameraRaysOnly(Mul(M, Base, RW, -560, -120), -160), MP_BaseColor);
		Connect(LitByCameraRaysOnly(Mul(M, Base, TW, -560, 380), 380), MP_SubsurfaceColor);
		Connect(LitByCameraRaysOnly(Mul(M, ScalarParam(M, TEXT("Specular"), 0.5f, -900, 280), RW, -560, 280), 280), MP_Specular);
		M->BlendMode = BLEND_Masked;
		{
			UMaterialExpressionWorldPosition* WP = NewExpr<UMaterialExpressionWorldPosition>(M, -1100, 700);
			UMaterialExpression* Pass = Custom(M, TEXT("int3 c = (int3)floor(P / 0.15);\n")
				TEXT("uint h = (uint)c.x * 73856093u ^ (uint)c.y * 19349663u ^ (uint)c.z * 83492791u;\n")
				TEXT("h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;\n")
				TEXT("return (float)(h & 0xFFFFFFu) / 16777216.0 >= T ? 1.0 : 0.0;"), CMOT_Float1,
				{ { TEXT("P"), WP }, { TEXT("T"), LPT } }, -800, 720);
			UMaterialExpression* One = Scalar(M, 1.f, -800, 640);
			UMaterialExpressionPathTracingRayTypeSwitch* R = NewExpr<UMaterialExpressionPathTracingRayTypeSwitch>(M, -500, 700);
			R->Main.Connect(0, One);
			R->IndirectSpecular.Connect(0, One);
			R->IndirectDiffuse.Connect(0, Pass);
			R->IndirectVolume.Connect(0, Pass);
			R->Shadow.Connect(0, Pass);
			Connect(R, MP_OpacityMask);
		}
		break;
	}
	case ECatMasterMaterial::FrostedPanePT:
	{
		// Path-tracer twin of the Glass_Frosted window (UCatGraphicsSubsystem swaps "<MI>_PT" in while Mode 1 runs).
		// Blender: camera/glossy rays see Mix(0.42, Principled[transmission 0.95, rough 0.36, IOR 1.49, base
		// (0.913,0.905,0.863)], Translucent(0.93,0.913,0.855)); shadow and diffuse rays see Transparent 0.99.
		// The translucent lobe is a Lambertian transmitter of the real outdoor light; the PT's TwoSidedFoliage BSDF is
		// the same model (DiffuseColor = BaseColor, Lambertian transmission = SubsurfaceColor), so the pane is lit by
		// the actual sun / sky / neighbour walls instead of a calibrated DaylightGlow constant. The rough-glass part is
		// folded into the transmission colour (0.42 * translucent + 0.58 * 0.95 * base * ~0.9 Fresnel through the
		// slab = ~(0.84,0.83,0.79)); the 5% non-transmissive principled diffuse gives BaseColor ~0.026.
		M->SetShadingModel(MSM_TwoSidedFoliage);
		M->TwoSided = true;
		M->BlendMode = BLEND_Masked;
		Connect(VectorParam(M, TEXT("BaseColor"), FLinearColor(0.026f, 0.026f, 0.025f), -560, -200), MP_BaseColor);
		Connect(VectorParam(M, TEXT("TransmissionColor"), FLinearColor(0.84f, 0.83f, 0.79f), -560, 380), MP_SubsurfaceColor);
		Connect(ScalarParam(M, TEXT("Roughness"), 0.36f, -560, 80), MP_Roughness);
		Connect(ScalarParam(M, TEXT("Specular"), 0.5f, -560, 0), MP_Specular);
		// Camera and glossy rays see the pane; diffuse-bounce and shadow rays pass (Cycles' Transparent 0.99), so the
		// transmitted (diffuse) ray continues through the slab's outer face to the outdoors.
		UMaterialExpression* One = Scalar(M, 1.f, -800, 640);
		UMaterialExpression* Zero = Scalar(M, 0.f, -800, 720);
		UMaterialExpressionPathTracingRayTypeSwitch* R = NewExpr<UMaterialExpressionPathTracingRayTypeSwitch>(M, -500, 700);
		R->Main.Connect(0, One);
		R->IndirectSpecular.Connect(0, One);
		R->IndirectDiffuse.Connect(0, Zero);
		R->IndirectVolume.Connect(0, Zero);
		R->Shadow.Connect(0, Zero);
		Connect(R, MP_OpacityMask);
		break;
	}
	case ECatMasterMaterial::CatCoatCloth:
	{
		M->SetShadingModel(MSM_Cloth);
		M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true);
		UMaterialExpression* Base = TexturedInputs(M, 0.78f, 0.35f);
		// Fuzz colour = sheen tinted slightly toward white over the coat colour.
		UMaterialExpressionLinearInterpolate* Fuzz = NewExpr<UMaterialExpressionLinearInterpolate>(M, -300, 420);
		Fuzz->A.Connect(0, Base);
		Fuzz->B.Connect(0, Color(M, FLinearColor(1.f, 0.97f, 0.92f), -560, 480));
		Fuzz->Alpha.Connect(0, ScalarParam(M, TEXT("FuzzWhiten"), 0.25f, -560, 560));
		Connect(Fuzz, MP_SubsurfaceColor);
		Connect(ScalarParam(M, TEXT("Cloth"), 0.65f, -300, 560), MP_CustomData0);
		break;
	}
	case ECatMasterMaterial::CatFurCards:
	{
		// Fur cards: strand clumps cut out of BaseColorTex.A, lying on a long coat (glTF alphaMode BLEND/MASK).
		// * TwoSidedFoliage: light reaching a card from the far side passes through it (Translucency), as it does
		//   through real long hair - without it a plume seen against the light reads rust-dark. The coat's Cloth fuzz
		//   (base whitened by FuzzWhiten x Cloth) is folded into the base colour, so cards match the coat under them.
		// * Both faces shade with the vertex normal, which the GLB sets to the coat normal under each card vertex:
		//   Normal = (0, 0, TwoSidedSign) undoes the back-face flip, so neither face of a card goes dark.
		// * Masked with a per-pixel temporal dither on the alpha: soft strand edges once TSR resolves them.
		// * No shadow casting (shadow maps, ray-traced shadows, path-tracer shadow rays): card-on-card shadows read
		//   as shingles; the coat under the cards casts the cat's shadow.
		M->SetShadingModel(MSM_TwoSidedFoliage);
		M->TwoSided = true;
		M->BlendMode = BLEND_Masked;
		M->OpacityMaskClipValue = 0.5f;
		M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true);
		UMaterialExpressionTextureSampleParameter2D* Tex = TexParam(M, TEXT("BaseColorTex"), false, -1200, -200);
		UMaterialExpressionVectorParameter* Tint = VectorParam(M, TEXT("BaseColorTint"), FLinearColor::White, -1200, 40);
		UMaterialExpressionVertexColor* VC = NewExpr<UMaterialExpressionVertexColor>(M, -1400, 160);
		// Interchange's glTF parser pre-decodes COLOR_0 (SRGBToLinear, expecting the static-mesh build's sRGB
		// encode), but the skeletal-mesh build keeps the decoded value: re-encode so the card gets the glTF's
		// linear colour back (VertexColorSRGB 0 = use the vertex colour as stored).
		UMaterialExpression* VCLin = Custom(M,
			TEXT("float3 c = saturate(C);\n")
			TEXT("float3 e = lerp(12.92 * c, 1.055 * pow(c, 1.0 / 2.4) - 0.055, step(0.0031308, c));\n")
			TEXT("return lerp(c, e, K);"), CMOT_Float3,
			{ { TEXT("C"), VC }, { TEXT("K"), ScalarParam(M, TEXT("VertexColorSRGB"), 1.f, -1400, 240) } }, -1150, 160);
		UMaterialExpression* Raw = Mul(M, Mul(M, Tex, Tint, -900, -120), VCLin, -700, -80);
		UMaterialExpression* Base = Custom(M, TEXT("return lerp(B, float3(1.0, 0.97, 0.92), W * C);"), CMOT_Float3,
			{ { TEXT("B"), Raw }, { TEXT("W"), ScalarParam(M, TEXT("FuzzWhiten"), 0.25f, -760, 420) },
			  { TEXT("C"), ScalarParam(M, TEXT("Cloth"), 0.65f, -760, 500) } }, -500, -80);
		Connect(Base, MP_BaseColor);
		Connect(Mul(M, Base, ScalarParam(M, TEXT("Translucency"), 0.6f, -760, 300), -500, 300), MP_SubsurfaceColor);
		Connect(ScalarParam(M, TEXT("Roughness"), 0.74f, -500, 0), MP_Roughness);
		Connect(ScalarParam(M, TEXT("Specular"), 0.18f, -500, 80), MP_Specular);
		UMaterialExpressionTwoSidedSign* Sign = NewExpr<UMaterialExpressionTwoSidedSign>(M, -900, 420);
		Connect(Custom(M, TEXT("return float3(0.0, 0.0, S);"), CMOT_Float3, { { TEXT("S"), Sign } }, -600, 420), MP_Normal);
		UMaterialExpressionCustom* Alpha = Custom(M,
			TEXT("float n = InterleavedGradientNoise(Parameters.SvPosition.xy, View.StateFrameIndexMod8);\n")
			TEXT("return saturate(A * TA * K + (n - 0.5) * D);"), CMOT_Float1,
			{ { TEXT("A"), Tex }, { TEXT("TA"), Tint },
			  { TEXT("K"), ScalarParam(M, TEXT("AlphaScale"), 1.4f, -1200, 560) },
			  { TEXT("D"), ScalarParam(M, TEXT("AlphaDither"), 0.5f, -1200, 640) } }, -800, 600);
		WireOutput(Alpha, 0, TEXT("A"));
		WireOutput(Alpha, 1, TEXT("A"));
		UMaterialExpression* Zero = Scalar(M, 0.f, -800, 760);
		UMaterialExpressionShadowReplace* NoShadowMap = NewExpr<UMaterialExpressionShadowReplace>(M, -500, 600);
		NoShadowMap->Default.Connect(0, Alpha);
		NoShadowMap->Shadow.Connect(0, Zero);
		UMaterialExpressionRayTracingQualitySwitch* NoRtShadow = NewExpr<UMaterialExpressionRayTracingQualitySwitch>(M, -350, 600);
		NoRtShadow->Normal.Connect(0, NoShadowMap);
		NoRtShadow->RayTraced.Connect(0, Zero);
		// path tracer: its own branch (it runs as ray tracing, so the switch above would hide the cards from camera rays)
		UMaterialExpressionPathTracingRayTypeSwitch* PT = NewExpr<UMaterialExpressionPathTracingRayTypeSwitch>(M, -350, 760);
		PT->Main.Connect(0, Alpha);
		PT->IndirectSpecular.Connect(0, Alpha);
		PT->IndirectDiffuse.Connect(0, Alpha);
		PT->IndirectVolume.Connect(0, Alpha);
		PT->Shadow.Connect(0, Zero);
		UMaterialExpressionPathTracingQualitySwitch* Q = NewExpr<UMaterialExpressionPathTracingQualitySwitch>(M, -150, 640);
		Q->Normal.Connect(0, NoRtShadow);
		Q->PathTraced.Connect(0, PT);
		Connect(Q, MP_OpacityMask);
		break;
	}
	case ECatMasterMaterial::CatFurStrands:
	{
		// Strand fur from tools/cats/groom.py: the Hair shading model (Marschner R / TT / TRT lobes, Scatter = the
		// multiple scattering of light-coloured fur, Backlit = light through the fur seen against the light); pins:
		// Metallic = Scatter, CustomData0 = Backlit. Colour = the groom's per-vertex colour (the coat albedo under the
		// root, darker root / paler tip) x BaseColorTint, mapped per renderer toward the reference photos' apricot:
		// * path tracer: full multiple scattering between hairs washes a mid colour out to cream, so the colour is
		//   saturated (PTSaturation) and darkened (PTGain) before the BSDF turns it into absorption;
		// * raster (Lumen, with the uniform sky-lighting integration the graphics subsystem sets): close to the path
		//   tracer mapping, deepened (pow(c, RasterGamma > 1) x RasterGain): the real-time multiple-scattering estimate
		//   washes a light colour out to cream more than the path tracer does.
		//   Saturation stays moderate: pushed further it clips the apricot's blue to 0 and the fur goes olive under the
		//   room's teal bounce light.
		M->SetShadingModel(MSM_Hair);
		M->SetUsageByFlag(MATUSAGE_HairStrands, true);
		UMaterialExpressionHairAttributes* HA = NewExpr<UMaterialExpressionHairAttributes>(M, -1500, 0);
		UMaterialExpressionVectorParameter* Tint = VectorParam(M, TEXT("BaseColorTint"), FLinearColor::White, -1500, 260);
		const TCHAR* SatCode =
			TEXT("float3 c = C * T;\n")
			TEXT("float l = dot(c, float3(0.2126, 0.7152, 0.0722));\n")
			TEXT("c = max(lerp(l.xxx, c, S), 0.0);\n");
		// raster also compresses the coat's stripe contrast (luminance toward RasterMidLuma, hue kept): the real-time
		// BSDF's absorption turns a modestly darker tabby stripe near black
		UMaterialExpressionCustom* RasterBase = Custom(M, FString(SatCode) +
			TEXT("float lc = max(dot(c, float3(0.2126, 0.7152, 0.0722)), 1e-4);\n")
			TEXT("c *= lerp(Lm, lc, K) / lc;\n")
			TEXT("return saturate(pow(c, Gm) * G);"), CMOT_Float3,
			{ { TEXT("C"), HA }, { TEXT("T"), Tint },
			  { TEXT("S"), ScalarParam(M, TEXT("RasterSaturation"), 1.2f, -1500, 400) },
			  { TEXT("K"), ScalarParam(M, TEXT("RasterContrast"), 0.8f, -1700, 400) },
			  { TEXT("Lm"), ScalarParam(M, TEXT("RasterMidLuma"), 0.38f, -1700, 480) },
			  { TEXT("Gm"), ScalarParam(M, TEXT("RasterGamma"), 1.25f, -1500, 480) },
			  { TEXT("G"), ScalarParam(M, TEXT("RasterGain"), 0.75f, -1500, 560) } }, -900, -60);
		WireOutput(RasterBase, 0, TEXT("BaseColor"));
		UMaterialExpressionCustom* PTBase = Custom(M, FString(SatCode) + TEXT("return saturate(c * G);"), CMOT_Float3,
			{ { TEXT("C"), HA }, { TEXT("T"), Tint },
			  { TEXT("S"), ScalarParam(M, TEXT("PTSaturation"), 1.3f, -1500, 680) },
			  { TEXT("G"), ScalarParam(M, TEXT("PTGain"), 0.9f, -1500, 760) } }, -900, 160);
		WireOutput(PTBase, 0, TEXT("BaseColor"));
		UMaterialExpressionPathTracingQualitySwitch* Q = NewExpr<UMaterialExpressionPathTracingQualitySwitch>(M, -500, 0);
		Q->Normal.Connect(0, RasterBase);
		Q->PathTraced.Connect(0, PTBase);
		Connect(Q, MP_BaseColor);
		Connect(ScalarParam(M, TEXT("Scatter"), 1.0f, -500, 160), MP_Metallic);
		Connect(ScalarParam(M, TEXT("Specular"), 0.15f, -500, 240), MP_Specular);
		Connect(ScalarParam(M, TEXT("Roughness"), 0.55f, -500, 320), MP_Roughness);
		Connect(ScalarParam(M, TEXT("Backlit"), 0.7f, -500, 400), MP_CustomData0);
		break;
	}
	case ECatMasterMaterial::CatFurDenoise:
	{
		// The cat's shell fur (M_CatFurShell) is alpha-tested layers whose clump edges crawl and sparkle as the cat or
		// the camera moves, which TSR alone cannot settle. Filter it before the temporal pass, as the denoisers behind
		// Lumen's own GI do: a depth-aware 5x5 Gaussian over the fur pixels only. The shells tag themselves in the GBuffer
		// with no extra pass (a custom-depth pass over all the layers cost ~1.5 ms): shading model Cloth with the cloth
		// amount exactly FurTag/255 (CustomData.a, 8 bit), a value no other material uses. Neighbours that are not fur or
		// sit at another depth (the silhouette, the floor behind) get no weight. The graphics subsystem adds it in the Lumen
		// mode only. SceneTextureLookup returns the pre-exposed colour and the post-process output is taken as absolute
		// (x PreExposure), hence OneOverPreExposure.
		M->MaterialDomain = MD_PostProcess;
		M->BlendableLocation = BL_SceneColorBeforeDOF;
		M->SetShadingModel(MSM_Unlit);
		UMaterialExpressionSceneTexture* Col = NewExpr<UMaterialExpressionSceneTexture>(M, -1100, -200);
		Col->SceneTextureId = PPI_PostProcessInput0;
		UMaterialExpressionSceneTexture* SDepth = NewExpr<UMaterialExpressionSceneTexture>(M, -1100, 0);
		SDepth->SceneTextureId = PPI_SceneDepth;
		UMaterialExpressionSceneTexture* SModel = NewExpr<UMaterialExpressionSceneTexture>(M, -1100, 150);
		SModel->SceneTextureId = PPI_ShadingModelID;
		UMaterialExpressionSceneTexture* STag = NewExpr<UMaterialExpressionSceneTexture>(M, -1100, 300);
		STag->SceneTextureId = PPI_Opacity;
		const FString Code = TEXT(
			"float2 uvC = GetDefaultSceneTextureUV(Parameters, 14);\n"
			"float2 uvD = GetDefaultSceneTextureUV(Parameters, 1);\n"
			"float2 tC = GetSceneTextureViewSize(14).zw;\n"
			"float2 tD = GetSceneTextureViewSize(1).zw;\n"
			"float3 c0 = SceneTextureLookup(uvC, 14, false).rgb;\n"
			"float sd0 = SceneTextureLookup(uvD, 1, false).r;\n"
			"bool fur = (uint)round(SceneTextureLookup(uvD, 23, false).r) == SHADINGMODELID_CLOTH && abs(SceneTextureLookup(uvD, 10, false).r * 255.0 - FurTag) < 0.5;\n"
			"if (Debug > 0.5) return (fur ? float3(0, 1, 0) : c0) * ResolvedView.OneOverPreExposure;\n"
			"if (Strength <= 0.0 || !fur) return c0 * ResolvedView.OneOverPreExposure;\n"
			"float tol = 1.0 + DepthTol * sd0;\n"
			"float inv2s2 = 1.0 / (2.0 * Sigma * Sigma);\n"
			"float3 acc = c0;\n"
			"float ws = 1.0;\n"
			"[unroll] for (int y = -2; y <= 2; y++)\n"
			"[unroll] for (int x = -2; x <= 2; x++)\n"
			"{\n"
			"  if (x == 0 && y == 0) continue;\n"
			"  float2 o = float2(x, y);\n"
			"  float2 u = uvD + o * tD;\n"
			"  bool f = (uint)round(SceneTextureLookup(u, 23, false).r) == SHADINGMODELID_CLOTH && abs(SceneTextureLookup(u, 10, false).r * 255.0 - FurTag) < 0.5;\n"
			"  float w = f ? exp(-dot(o, o) * inv2s2) * saturate(1.0 - abs(SceneTextureLookup(u, 1, false).r - sd0) / tol) : 0.0;\n"
			"  acc += SceneTextureLookup(uvC + o * tC, 14, false).rgb * w;\n"
			"  ws += w;\n"
			"}\n"
			"return lerp(c0, acc / ws, Strength) * ResolvedView.OneOverPreExposure;");
		UMaterialExpressionCustom* E = Custom(M, Code, CMOT_Float3,
			{ { TEXT("Col"), Col }, { TEXT("SDepth"), SDepth }, { TEXT("SModel"), SModel }, { TEXT("STag"), STag },
			  { TEXT("Strength"), ScalarParam(M, TEXT("Strength"), 1.f, -1100, 400) },
			  { TEXT("Sigma"), ScalarParam(M, TEXT("Sigma"), 1.2f, -1100, 480) },
			  { TEXT("DepthTol"), ScalarParam(M, TEXT("DepthTol"), 0.01f, -1100, 560) },
			  // the 8-bit cloth amount M_CatFurShell writes (CatFurTag)
			  { TEXT("FurTag"), ScalarParam(M, TEXT("FurTag"), CatFurTag, -1100, 640) },
			  // Debug 1: fur pixels green (-CatFurDenoiseDebug)
			  { TEXT("Debug"), ScalarParam(M, TEXT("Debug"), 0.f, -1100, 720) } }, -600, 0);
		Connect(E, MP_EmissiveColor);
		break;
	}
	case ECatMasterMaterial::CatFurShell:
	{
		// Shell fur (tools/cats/shells.py): each layer is a skinned copy of the coat, offset along the way the fur lies;
		// this draws the cross-sections of soft fur clumps on it, at two scales (fine clumps of CellSize and tufts of
		// CellSize x TuftScale). A clump = the nearest jittered point of a 3D grid of cells over the hair's ROOT
		// position (UV1 = root x, y; UV2 = root z, 1 - layer height h: glTF flips V), so the pattern keeps one size over
		// the whole body, lines up through the layers and moves with the skin.
		// Each clump has its own length and thickness and tapers to its tip; edges are anti-aliased over the pixel
		// footprint. Nothing is random per frame (no temporal dither): no grain under TSR, nothing to shimmer.
		// Distance (pixel footprint from the depth, not from derivatives, which explode at the silhouette): each scale
		// fades out once its clumps span less than a few pixels - the tufts keep a fluffy outline across a room - and
		// past the tufts the layers turn solid up to Cover, a soft coat.
		// Colour = the coat texture, stripes softened (Contrast toward MidLuma) and a touch more saturated, a little
		// darker at the root, paler at the tip. Cloth shading like the coat under it (its sheen = the fur's scatter).
		// Layer 0 (h = 0, the slot shells.py names Mat_FurBase) is the furred coat itself, solid: the gaps between the
		// clumps show the fur's own root colour rather than the plain coat's, which read as pale dabs. The path tracer
		// wears strand fur over it (the shell layers are hidden from ray tracing), so there it keeps the coat's colour.
		M->SetShadingModel(MSM_Cloth);
		M->BlendMode = BLEND_Masked;
		M->OpacityMaskClipValue = 0.5f;
		M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true);
		UMaterialExpressionTextureSampleParameter2D* Tex = TexParam(M, TEXT("BaseColorTex"), false, -1400, -200);
		UMaterialExpressionVectorParameter* Tint = VectorParam(M, TEXT("BaseColorTint"), FLinearColor::White, -1400, 40);
		UMaterialExpressionTextureCoordinate* UV1 = NewExpr<UMaterialExpressionTextureCoordinate>(M, -1400, 160);
		UV1->CoordinateIndex = 1;
		UMaterialExpressionTextureCoordinate* UV2 = NewExpr<UMaterialExpressionTextureCoordinate>(M, -1400, 240);
		UV2->CoordinateIndex = 2;
		UMaterialExpressionPixelDepth* Depth = NewExpr<UMaterialExpressionPixelDepth>(M, -1400, 300);
		const FString Code = TEXT(
			"float h = 1.0 - ZH.y;\n"
			"float3 rw = float3(XY.x, XY.y, ZH.x);\n"
			"float pxm = Dep * 0.02 / (ResolvedView.ViewToClip[1][1] * ResolvedView.ViewSizeAndInvSize.y);\n"
			"float a = 0.0;\n"
			"float3 bv = 0.5;\n"
			"float t = 0.0;\n"
			"float lodC = 0.0;\n"
			"[unroll] for (int oct = 0; oct < 2; oct++)\n"
			"{\n"
			"  float cs = oct == 0 ? Cell : Cell * Coarse;\n"
			"  float3 rp = rw / cs + oct * 17.31;\n"
			"  float fpd = pxm / cs;\n"
			"  float3 fw3 = abs(ddx(rp)) + abs(ddy(rp));\n"
			"  float fp = clamp(length(fw3) * 0.7, fpd * 0.5, fpd * 2.0) + 1e-4;\n"
			"  float3 ci = floor(rp);\n"
			"  float3 o = -step(rp - ci, 0.5);\n"
			"  float bd = 1e9;\n"
			"  float3 br = 0;\n"
			"  [unroll] for (int k = 0; k < 8; k++)\n"
			"  {\n"
			"    float3 c = ci + o + float3(k & 1, (k >> 1) & 1, (k >> 2) & 1);\n"
			"    uint3 v = asuint(int3(c) + 1048576);\n"
			"    v = v * 1664525u + 1013904223u;\n"
			"    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;\n"
			"    v ^= v >> 16u;\n"
			"    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;\n"
			"    float3 r = float3(v) * (1.0 / 4294967296.0);\n"
			"    float d = length(rp - (c + 0.5 + (r - 0.5) * Jitter));\n"
			"    if (d < bd) { bd = d; br = r; }\n"
			"  }\n"
			"  float lf = lerp(LenMin, 1.0, frac(br.x * 17.13 + br.y * 3.71));\n"
			"  float th = lerp(0.8, 1.2, frac(br.y * 11.71 + br.z * 5.37));\n"
			"  float to = saturate(h / lf);\n"
			"  float rad = h <= lf ? (oct == 0 ? Radius : CoarseRadius) * th * pow(saturate(1.0 - to), Taper) : 0.0;\n"
			"  float vis = 1.0 - saturate((fpd - LodStart) / max(LodEnd - LodStart, 1e-3));\n"
			"  float ao = saturate((rad - bd) / fp + 0.5) * vis;\n"
			"  if (ao > a) { a = ao; bv = br; t = to; }\n"
			"  if (oct == 1) { lodC = 1.0 - vis; }\n"
			"}\n"
			"a = lerp(a, h <= Cover ? 1.0 : 0.0, lodC);\n"
			"if (h < 1e-3) a = 1.0;\n"
			"float3 b = Base * Gain;\n"
			"float l = max(dot(b, float3(0.2126, 0.7152, 0.0722)), 1e-4);\n"
			"b = max(lerp(l.xxx, b, Sat), 0.0);\n"
			"b *= lerp(Mid, l, Contrast) / l;\n"
			"float shade = lerp(RootDark, 1.0, saturate(h));\n"
			"float var = 1.0 + (frac(bv.z * 13.13 + bv.x * 2.93) - 0.5) * 2.0 * Vary * (1.0 - lodC);\n"
			"float3 col = lerp(b * shade, Cream, TipPale * smoothstep(0.55, 1.0, t)) * var;\n"
			"return float4(saturate(col), a);");
		UMaterialExpressionCustom* E = Custom(M, Code, CMOT_Float4,
			{ { TEXT("XY"), UV1 }, { TEXT("ZH"), UV2 }, { TEXT("Dep"), Depth }, { TEXT("Base"), Mul(M, Tex, Tint, -1150, -120) },
			  { TEXT("Cell"), ScalarParam(M, TEXT("CellSize"), 0.003f, -1400, 320) },
			  { TEXT("Radius"), ScalarParam(M, TEXT("StrandRadius"), 0.45f, -1400, 400) },
			  { TEXT("Coarse"), ScalarParam(M, TEXT("TuftScale"), 2.6f, -1600, 400) },
			  { TEXT("CoarseRadius"), ScalarParam(M, TEXT("TuftRadius"), 0.38f, -1600, 480) },
			  { TEXT("Jitter"), ScalarParam(M, TEXT("Jitter"), 0.8f, -1400, 480) },
			  { TEXT("LenMin"), ScalarParam(M, TEXT("LengthMin"), 0.7f, -1400, 560) },
			  { TEXT("Taper"), ScalarParam(M, TEXT("Taper"), 0.4f, -1400, 640) },
			  { TEXT("LodStart"), ScalarParam(M, TEXT("LodStart"), 0.3f, -1400, 720) },
			  { TEXT("LodEnd"), ScalarParam(M, TEXT("LodEnd"), 0.6f, -1400, 800) },
			  { TEXT("Cover"), ScalarParam(M, TEXT("Cover"), 0.6f, -1400, 880) },
			  { TEXT("RootDark"), ScalarParam(M, TEXT("RootDark"), 0.93f, -1400, 960) },
			  { TEXT("TipPale"), ScalarParam(M, TEXT("TipPale"), 0.05f, -1400, 1040) },
			  { TEXT("Vary"), ScalarParam(M, TEXT("Vary"), 0.04f, -1400, 1120) },
			  { TEXT("Sat"), ScalarParam(M, TEXT("Saturation"), 1.45f, -1600, 1120) },
			  { TEXT("Gain"), ScalarParam(M, TEXT("Gain"), 0.7f, -1600, 1040) },
			  { TEXT("Contrast"), ScalarParam(M, TEXT("StripeContrast"), 0.8f, -1600, 1200) },
			  { TEXT("Mid"), ScalarParam(M, TEXT("MidLuma"), 0.4f, -1600, 1280) },
			  { TEXT("Cream"), VectorParam(M, TEXT("TipColor"), FLinearColor(0.89f, 0.73f, 0.53f), -1400, 1200) } }, -800, 0);
		UMaterialExpressionCustom* Col = Custom(M, TEXT("return C.rgb;"), CMOT_Float3, { { TEXT("C"), E } }, -500, -40);
		UMaterialExpressionPathTracingQualitySwitch* PtCol = NewExpr<UMaterialExpressionPathTracingQualitySwitch>(M, -300, -40);
		PtCol->Normal.Connect(0, Col);
		PtCol->PathTraced.Connect(0, Mul(M, Tex, Tint, -500, -120));
		Connect(PtCol, MP_BaseColor);
		Connect(Custom(M, TEXT("return C.a;"), CMOT_Float1, { { TEXT("C"), E } }, -500, 200), MP_OpacityMask);
		Connect(Custom(M, TEXT("return lerp(C, float3(1.0, 0.97, 0.92), W);"), CMOT_Float3,
			{ { TEXT("C"), Col }, { TEXT("W"), ScalarParam(M, TEXT("FuzzWhiten"), 0.25f, -800, 420) } }, -500, 280), MP_SubsurfaceColor);
		// cloth amount 0.6 = exactly CatFurTag / 255: the fur filter's tag (a constant, not a parameter, so it cannot drift)
		Connect(Scalar(M, CatFurTag / 255.f, -500, 340), MP_CustomData0);
		Connect(Custom(M, TEXT("return lerp(A, 1.0, saturate(1.0 - Z.y));"), CMOT_Float1,
			{ { TEXT("Z"), UV2 }, { TEXT("A"), ScalarParam(M, TEXT("RootAO"), 0.9f, -800, 500) } }, -500, 400), MP_AmbientOcclusion);
		Connect(ScalarParam(M, TEXT("Roughness"), 0.8f, -500, 460), MP_Roughness);
		Connect(ScalarParam(M, TEXT("Specular"), 0.3f, -500, 520), MP_Specular);
		// Lumen's short-range AO searches the depth buffer for occluders, and to it the layers are steps: the clumps'
		// gaps read as deep crevices and go brown. Each layer writes its depth pushed back toward the skin by DepthPush
		// x its height off the skin (UV3.x, m -> cm), so the search sees a nearly smooth coat; below 1 no layer can go
		// behind the skin, and the layers keep their order.
		UMaterialExpressionTextureCoordinate* UV3 = NewExpr<UMaterialExpressionTextureCoordinate>(M, -800, 600);
		UV3->CoordinateIndex = 3;
		Connect(Custom(M, TEXT("return P * H.x * 100.0;"), CMOT_Float1,
			{ { TEXT("H"), UV3 }, { TEXT("P"), ScalarParam(M, TEXT("DepthPush"), 0.8f, -800, 680) } }, -500, 600), MP_PixelDepthOffset);
		break;
	}
	case ECatMasterMaterial::CatCoatSpecular:
	{
		M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true);
		TexturedInputs(M, 0.55f, 0.12f);
		break;
	}
	case ECatMasterMaterial::CatEye:
	{
		M->SetShadingModel(MSM_ClearCoat);
		M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true);
		TexturedInputs(M, 0.08f, 0.5f);
		Connect(ScalarParam(M, TEXT("ClearCoat"), 0.35f, -300, 420), MP_CustomData0);
		Connect(ScalarParam(M, TEXT("ClearCoatRoughness"), 0.03f, -300, 500), MP_CustomData1);
		// Catchlight (raster only): the path tracer's eyes mirror the window or a lamp as a bright point; Lumen's denoised
		// reflections lose a highlight that small on a 2 cm eyeball, and without it the eye reads flat ("dead"). Like
		// character renderers do, a soft glint from a virtual light just above the camera: where the eye's mirror direction
		// meets that light, emissive at CatchlightLevel x the frame's exposure scale (so it shows the same in a sunlit room
		// and a dim one). The path tracer keeps its real reflections.
		{
			UMaterialExpressionPixelNormalWS* N = NewExpr<UMaterialExpressionPixelNormalWS>(M, -1100, 640);
			UMaterialExpressionCameraVectorWS* V = NewExpr<UMaterialExpressionCameraVectorWS>(M, -1100, 720);
			UMaterialExpressionEyeAdaptation* EA = NewExpr<UMaterialExpressionEyeAdaptation>(M, -1100, 800);
			UMaterialExpressionCustom* Glint = Custom(M,
				TEXT("float3 r = reflect(-V, normalize(N));\n")
				TEXT("float3 up = normalize(ResolvedView.ViewToTranslatedWorld[1].xyz);\n")
				TEXT("float3 rt = normalize(ResolvedView.ViewToTranslatedWorld[0].xyz);\n")
				TEXT("float3 l = normalize(V + Up * up + Side * rt);\n")
				TEXT("float c = cos(radians(Size));\n")
				TEXT("float s = smoothstep(c, lerp(c, 1.0, 0.45), dot(r, l));\n")
				TEXT("return Level * s / max(EA, 1e-6);"), CMOT_Float1,
				{ { TEXT("N"), N }, { TEXT("V"), V }, { TEXT("EA"), EA },
				  { TEXT("Level"), ScalarParam(M, TEXT("CatchlightLevel"), 0.55f, -1100, 880) },
				  { TEXT("Size"), ScalarParam(M, TEXT("CatchlightSize"), 12.f, -1100, 960) },
				  { TEXT("Up"), ScalarParam(M, TEXT("CatchlightUp"), 0.5f, -1100, 1040) },
				  { TEXT("Side"), ScalarParam(M, TEXT("CatchlightSide"), 0.3f, -1100, 1120) } }, -700, 760);
			UMaterialExpressionPathTracingQualitySwitch* Q = NewExpr<UMaterialExpressionPathTracingQualitySwitch>(M, -400, 760);
			Q->Normal.Connect(0, Glint);
			Q->PathTraced.Connect(0, Scalar(M, 0.f, -700, 900));
			Connect(Q, MP_EmissiveColor);
		}
		break;
	}
	case ECatMasterMaterial::VehiclePaint:
	{
		M->SetShadingModel(MSM_ClearCoat);
		M->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		UMaterialExpressionPerInstanceCustomData* R = NewExpr<UMaterialExpressionPerInstanceCustomData>(M, -1000, -300);
		UMaterialExpressionPerInstanceCustomData* G = NewExpr<UMaterialExpressionPerInstanceCustomData>(M, -1000, -200);
		UMaterialExpressionPerInstanceCustomData* B = NewExpr<UMaterialExpressionPerInstanceCustomData>(M, -1000, -100);
		R->DataIndex = 0; G->DataIndex = 1; B->DataIndex = 2;
		R->ConstDefaultValue = 0.55f; G->ConstDefaultValue = 0.05f; B->ConstDefaultValue = 0.04f;
		UMaterialExpressionAppendVector* RG = NewExpr<UMaterialExpressionAppendVector>(M, -800, -250);
		RG->A.Connect(0, R);
		RG->B.Connect(0, G);
		UMaterialExpressionAppendVector* RGB = NewExpr<UMaterialExpressionAppendVector>(M, -650, -200);
		RGB->A.Connect(0, RG);
		RGB->B.Connect(0, B);
		Connect(RGB, MP_BaseColor);
		// Cycles' paints: dark metallics ~0.72-0.76, white ~0.18 (NV_CarPaint_141619 / 4D535B / EAECEF), roughness ~0.14,
		// coat ~0.95 / 0.03. Metallic follows the per-instance colour's luminance between those two ends.
		const FString MetalCode = TEXT("float l = dot(C, float3(0.2126, 0.7152, 0.0722));\nreturn lerp(Dark, Light, saturate(l * 1.2));");
		Connect(Custom(M, MetalCode, CMOT_Float1, { { TEXT("C"), RGB },
			{ TEXT("Dark"), ScalarParam(M, TEXT("MetallicDark"), 0.75f, -800, -40) },
			{ TEXT("Light"), ScalarParam(M, TEXT("MetallicLight"), 0.2f, -800, 40) } }, -500, -60), MP_Metallic);
		Connect(ScalarParam(M, TEXT("Roughness"), 0.15f, -500, 20), MP_Roughness);
		Connect(Scalar(M, 0.5f, -500, 100), MP_Specular);
		Connect(ScalarParam(M, TEXT("ClearCoat"), 0.95f, -500, 180), MP_CustomData0);
		Connect(ScalarParam(M, TEXT("ClearCoatRoughness"), 0.03f, -500, 260), MP_CustomData1);
		break;
	}
	case ECatMasterMaterial::GrassTuft:
	{
		M->SetShadingModel(MSM_TwoSidedFoliage);
		M->TwoSided = true;
		M->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		M->DitheredLODTransition = true;  // the patches' far versions cross-fade instead of popping
		// Per-blade colour: UV1.x = (index + 0.5) / 4 of the blade's own source material (the exporter's patches keep
		// each blade's material), the family's four colours set on its instance. Brightness drifts over a few metres of
		// world space: a per-instance random made each 25 cm patch a tile of its own (a checkerboard across the lawn).
		UMaterialExpressionWorldPosition* Rnd = NewExpr<UMaterialExpressionWorldPosition>(M, -1000, -300);
		UMaterialExpressionTextureCoordinate* BladeUV = NewExpr<UMaterialExpressionTextureCoordinate>(M, -1000, -380);
		BladeUV->CoordinateIndex = 1;
		const FString Pick = TEXT(
			"int k = (int)floor(saturate(UV.x) * 3.999);\n"
			"float3 c = k == 0 ? C0.rgb : (k == 1 ? C1.rgb : (k == 2 ? C2.rgb : C3.rgb));\n"
			"float v = sin(R.x * 0.0041 + sin(R.y * 0.0023)) * sin(R.y * 0.0037 + 1.3 * sin(R.x * 0.0029));\n"
			"return c * (1.0 + 0.07 * v);");
		UMaterialExpressionCustom* Base = Custom(M, Pick, CMOT_Float3, {
			{ TEXT("UV"), BladeUV }, { TEXT("R"), Rnd },
			{ TEXT("C0"), VectorParam(M, TEXT("ColorLush"), FLinearColor(0.037f, 0.100f, 0.012f), -1000, -220) },
			{ TEXT("C1"), VectorParam(M, TEXT("ColorMeadow"), FLinearColor(0.072f, 0.147f, 0.021f), -1000, -140) },
			{ TEXT("C2"), VectorParam(M, TEXT("ColorOlive"), FLinearColor(0.117f, 0.184f, 0.032f), -1000, -60) },
			{ TEXT("C3"), VectorParam(M, TEXT("ColorStraw"), FLinearColor(0.238f, 0.184f, 0.072f), -1000, 20) } }, -700, -250);
		Connect(Base, MP_BaseColor);
		// Cycles' blades are opaque Principled (no transmission): keep foliage translucency subtle
		Connect(Mul(M, Base, Scalar(M, 0.25f, -700, -60), -500, -80), MP_SubsurfaceColor);
		Connect(Scalar(M, 0.5f, -500, 0), MP_Roughness);
		Connect(Scalar(M, 0.5f, -500, 60), MP_Specular);
		UMaterialExpressionWorldPosition* WP = NewExpr<UMaterialExpressionWorldPosition>(M, -1200, 200);
		UMaterialExpressionObjectPositionWS* OP = NewExpr<UMaterialExpressionObjectPositionWS>(M, -1200, 280);
		TArray<TPair<FName, UMaterialExpression*>> In = {
			{ TEXT("WP"), WP }, { TEXT("Pivot"), OP },
			{ TEXT("Height"), ScalarParam(M, TEXT("TuftHeight"), 5.f, -1200, 360) },
			{ TEXT("HS"), MPC ? (UMaterialExpression*)MpcParam(M, MPC, TEXT("GrassHeight"), -1400, 360) : (UMaterialExpression*)Scalar(M, 1.f, -1400, 360) },
			{ TEXT("T"), MPC ? (UMaterialExpression*)MpcParam(M, MPC, TEXT("WindTime"), -1200, 440) : (UMaterialExpression*)NewExpr<UMaterialExpressionTime>(M, -1200, 440) },
		};
		for (int32 I = 0; I < 3; ++I)
		{
			const FName P(*FString::Printf(TEXT("CatPos%d"), I));
			In.Add({ P, MPC ? (UMaterialExpression*)MpcParam(M, MPC, P, -1200, 520 + I * 80) : (UMaterialExpression*)Color(M, FLinearColor(0, 0, -100000.f), -1200, 520 + I * 80) });
		}
		const FString Bend = TEXT(
			// TuftHeight: the blades' tall end (p90, cm); HS: cat.grass.Height, scaling every blade up from the patch
			// base. Sway and paw push are fractions of the scaled height, so short blades move like tall ones.
			"float rel = WP.z - Pivot.z;\n"
			"float H = max(Height * HS, 0.5);\n"
			"float h = saturate(rel * HS / H);\n"
			"float w = h * h;\n"
			"float ph = dot(WP.xy, float2(0.013, 0.011));\n"
			"float2 wind = float2(sin(T * 1.7 + ph) + 0.35 * sin(T * 3.9 + ph * 2.3), cos(T * 1.3 + ph * 1.7)) * 0.12 * H;\n"
			"float3 off = float3(wind * w, rel * (HS - 1.0));\n"
			"float4 cs[3] = { CatPos0, CatPos1, CatPos2 };\n"
			"for (int i = 0; i < 3; ++i)\n"
			"{\n"
			"    float2 d = WP.xy - cs[i].xy;\n"
			"    float dist = length(d);\n"
			"    float r = max(cs[i].w, 1.0);\n"
			"    float k = saturate(1.0 - dist / r) * step(abs(Pivot.z - cs[i].z), 60.0);\n"
			"    float2 dir = dist > 0.01 ? d / dist : float2(1.0, 0.0);\n"
			"    off.xy += dir * k * 0.8 * H * w;\n"
			"    off.z -= k * H * 0.55 * w;\n"
			"}\n"
			"return off;");
		Connect(Custom(M, Bend, CMOT_Float3, In, -800, 300), MP_WorldPositionOffset);
		break;
	}
	case ECatMasterMaterial::LandingRing:
	{
		M->BlendMode = BLEND_Translucent;
		M->SetShadingModel(MSM_Unlit);
		M->TwoSided = true;
		UMaterialExpressionVectorParameter* C = VectorParam(M, TEXT("Color"), FLinearColor(0.2f, 1.f, 0.45f), -600, -200);
		Connect(Mul(M, C, ScalarParam(M, TEXT("Glow"), 3.f, -600, -80), -350, -150), MP_EmissiveColor);
		UMaterialExpressionWorldPosition* WP = NewExpr<UMaterialExpressionWorldPosition>(M, -900, 100);
		UMaterialExpressionObjectPositionWS* OP = NewExpr<UMaterialExpressionObjectPositionWS>(M, -900, 180);
		const FString Ring = TEXT(
			"float d = length(WP.xy - OP.xy) / max(R, 1.0);\n"
			"return saturate(smoothstep(0.70, 0.80, d) * (1.0 - smoothstep(0.90, 1.0, d))) * 0.85;");
		Connect(Custom(M, Ring, CMOT_Float1, { { TEXT("WP"), WP }, { TEXT("OP"), OP }, { TEXT("R"), ScalarParam(M, TEXT("RingRadius"), 17.f, -900, 260) } }, -500, 150), MP_Opacity);
		break;
	}
	case ECatMasterMaterial::FurTuft:
	{
		M->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);
		M->SetUsageByFlag(MATUSAGE_NiagaraMeshParticles, true);
		M->SetUsageByFlag(MATUSAGE_NiagaraSprites, true);
		Connect(VectorParam(M, TEXT("Color"), FLinearColor(0.8f, 0.6f, 0.4f), -500, -100), MP_BaseColor);
		Connect(Scalar(M, 0.85f, -500, 0), MP_Roughness);
		Connect(Scalar(M, 0.2f, -500, 80), MP_Specular);
		break;
	}
	case ECatMasterMaterial::SkyDome:
	{
		M->SetShadingModel(MSM_Unlit);
		M->TwoSided = true;
		M->bIsSky = true;
		UMaterialExpressionCameraVectorWS* Cam = NewExpr<UMaterialExpressionCameraVectorWS>(M, -1100, 0);
		// View direction = -CameraVector; the exporter's equirect is centred on +X_ue, UE's long-lat import on -Y_ue.
		UMaterialExpressionCustom* Dir = Custom(M, TEXT("float3 d = -C; return float3(d.y, -d.x, d.z);"), CMOT_Float3, { { TEXT("C"), Cam } }, -850, 0);
		UMaterialExpressionTextureSampleParameterCube* Sky = NewExpr<UMaterialExpressionTextureSampleParameterCube>(M, -600, 0);
		Sky->ParameterName = TEXT("SkyCube");
		Sky->Texture = LoadObject<UTextureCube>(nullptr, TEXT("/Engine/EngineResources/DefaultTextureCube.DefaultTextureCube"));
		Sky->Coordinates.Connect(0, Dir);
		Connect(Mul(M, Sky, ScalarParam(M, TEXT("SkyScale"), 1.f, -600, 200), -300, 50), MP_EmissiveColor);
		break;
	}
	case ECatMasterMaterial::ViewTransform:
	{
		// Replaces UE's filmic tonemapper with the source scene's own display transform so game frames are
		// graded exactly like the Cycles renders. The replacing-tonemapper pass receives scene colour with neither
		// exposure nor bloom applied and - measured with the DebugProbe switch below - without pre-exposure either
		// (Scene ~ absolute luminance; dividing by PreExposure made frames ~7 EV too bright). Apply the eye-adaptation
		// exposure, then look the scene-linear colour up in a log2-shaped LUT baked by Blender
		// (tools/graphics_audit/render_cycles_reference.py: N^3 lattice, strip of N slices along blue).
		M->MaterialDomain = MD_PostProcess;
		M->BlendableLocation = BL_ReplacingTonemapper;
		M->SetShadingModel(MSM_Unlit);
		UMaterialExpressionSceneTexture* Scene = NewExpr<UMaterialExpressionSceneTexture>(M, -1100, -100);
		Scene->SceneTextureId = PPI_PostProcessInput0;
		UMaterialExpressionTextureObjectParameter* Lut = NewExpr<UMaterialExpressionTextureObjectParameter>(M, -1100, 100);
		Lut->ParameterName = TEXT("ViewLUT");
		Lut->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
		Lut->SamplerType = SAMPLERTYPE_LinearColor;
		const FString Code = TEXT(
			"if (DebugProbe > 0.5) return saturate((log2(max(float3(EA, ResolvedView.PreExposure, dot(Scene.rgb, float3(0.2126, 0.7152, 0.0722))), 1e-12)) + 24.0) / 48.0);\n"
			"float3 c = max(Scene.rgb * EA * ExposureScale, 1e-10);\n"
			"float n = LutN;\n"
			"float3 s = saturate((log2(c / 0.18) - MinEV) / (MaxEV - MinEV)) * (n - 1.0);\n"
			"float b0 = min(floor(s.b), n - 2.0);\n"
			"float bf = s.b - b0;\n"
			"float2 uv = float2((s.r + 0.5) / (n * n), (s.g + 0.5) / n);\n"
			"float3 a = Texture2DSampleLevel(Lut, LutSampler, uv + float2(b0 / n, 0.0), 0).rgb;\n"
			"float3 b = Texture2DSampleLevel(Lut, LutSampler, uv + float2((b0 + 1.0) / n, 0.0), 0).rgb;\n"
			"return lerp(a, b, bf);");
		// The EyeAdaptation expression (not a bare EyeAdaptationLookup() in the custom code) is what makes the
		// material bind the exposure buffer; without it post-process shaders read an unbound default (~1),
		// i.e. unexposed luminance (measured: frames ~7 EV too bright).
		UMaterialExpressionEyeAdaptation* EA = NewExpr<UMaterialExpressionEyeAdaptation>(M, -1100, 580);
		UMaterialExpressionCustom* Tm = Custom(M, Code, CMOT_Float3, {
			{ TEXT("Scene"), Scene }, { TEXT("Lut"), Lut }, { TEXT("EA"), EA },
			{ TEXT("LutN"), ScalarParam(M, TEXT("LutN"), 64.f, -1100, 260) },
			{ TEXT("MinEV"), ScalarParam(M, TEXT("MinEV"), -14.f, -1100, 340) },
			{ TEXT("MaxEV"), ScalarParam(M, TEXT("MaxEV"), 8.f, -1100, 420) },
			{ TEXT("ExposureScale"), ScalarParam(M, TEXT("ExposureScale"), 1.f, -1100, 500) },
			// diagnostic: 1 = write (log2(exposure, pre-exposure, scene luminance) + 24) / 48 instead of the image
			{ TEXT("DebugProbe"), ScalarParam(M, TEXT("DebugProbe"), 0.f, -1100, 660) } }, -700, 0);
		Connect(Tm, MP_EmissiveColor);
		break;
	}
	case ECatMasterMaterial::FabricSheen:
	{
		// Cycles' Principled sheen (microfibre, Zeltner 2022) is a rim layer: a furnace test of weight 1 / roughness 0.5
		// gives directional albedo 0.02 face-on, 0.15 at N.V 0.5, 0.42 at N.V 0.2, and the base below is scaled by
		// (1 - weight * albedo). UE's Cloth model returns ~0.2 face-on (10x), which washed fabrics out (pink red
		// pillows, grey camel headboard). The layer is reproduced here as A(N.V) = 0.015 + K (1 - N.V)^P blended over
		// the base colour: sheen light is near-diffuse, so it is lit like the base and needs no extra lobe.
		M->TwoSided = false;
		UMaterialExpression* Base = TexturedInputs(M, 0.85f, 0.5f);
		UMaterialExpressionPixelNormalWS* N = NewExpr<UMaterialExpressionPixelNormalWS>(M, -900, -420);
		UMaterialExpressionCameraVectorWS* V = NewExpr<UMaterialExpressionCameraVectorWS>(M, -900, -500);
		const FString Code = TEXT(
			"float nv = saturate(abs(dot(normalize(N), normalize(V))));\n"
			"float w = saturate(W * (0.015 + K * pow(1.0 - nv, P)));\n"
			"return B * (1.0 - w) + S * w;");
		Connect(Custom(M, Code, CMOT_Float3, {
			{ TEXT("B"), Base }, { TEXT("N"), N }, { TEXT("V"), V },
			{ TEXT("S"), VectorParam(M, TEXT("SheenColor"), FLinearColor::White, -900, -640) },
			{ TEXT("W"), ScalarParam(M, TEXT("SheenWeight"), 0.5f, -900, -720) },
			{ TEXT("K"), ScalarParam(M, TEXT("SheenK"), 0.69f, -900, -800) },
			{ TEXT("P"), ScalarParam(M, TEXT("SheenP"), 2.16f, -900, -880) } }, -300, -300), MP_BaseColor);
		break;
	}
	case ECatMasterMaterial::Principled:
	{
		// Blender Principled BSDF, every input set per instance from materials.json (tools/ue_build_world.py). No
		// static switches: unbound textures sample the white / flat defaults, so all instances share one shader per
		// blend mode / shading model (the instance overrides) instead of a permutation per combination of maps.
		M->SetUsageByFlag(MATUSAGE_InstancedStaticMeshes, true);  // neighbourhood ISMs
		// translucent instances (Principled Alpha / Transparent mixes) are lit per pixel like the surfaces around
		// them; the volumetric default reads as self-lit under Lumen (bulb covers, soap bottles, acrylic)
		M->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
		UTexture2D* LinearWhite = SolidTexture(TEXT("/Game/Materials/Textures/T_LinearWhite"), FColor::White, false);
		UMaterialExpressionTextureSampleParameter2D* BaseTex = TexParam(M, TEXT("BaseColorTex"), false, -1300, -400);
		UMaterialExpressionVectorParameter* Tint = VectorParam(M, TEXT("BaseColorTint"), FLinearColor::White, -1300, -200);
		UMaterialExpressionMultiply* Base = Mul(M, BaseTex, Tint, -800, -320);
		Connect(Base, MP_BaseColor);
		Connect(MaskedScalar(M, LinearWhite, TEXT("Metallic"), 0.f, -800, -120), MP_Metallic);
		Connect(MaskedScalar(M, LinearWhite, TEXT("Roughness"), 0.5f, -800, 100), MP_Roughness);
		// Specular = F0(IOR) x 2 x Specular IOR Level / 0.08: a textured level is SpecularTex x that factor
		Connect(MaskedScalar(M, LinearWhite, TEXT("Specular"), 0.5f, -800, 300), MP_Specular);
		// tangent-space normal map at the Blender Normal Map strength (xy scaled)
		UMaterialExpressionTextureSampleParameter2D* NormTex = TexParam(M, TEXT("NormalTex"), true, -1300, 420);
		Connect(Custom(M, TEXT("return float3(N.xy * S, N.z);"), CMOT_Float3,
			{ { TEXT("N"), NormTex }, { TEXT("S"), ScalarParam(M, TEXT("NormalScale"), 1.f, -1300, 520) } }, -800, 440), MP_Normal);
		// emission: EmissionColor carries Blender's colour x strength in UE units (the build scales it)
		UMaterialExpressionTextureSampleParameter2D* EmTex = TexParam(M, TEXT("EmissionTex"), false, -1300, 620);
		Connect(Mul(M, EmTex, VectorParam(M, TEXT("EmissionColor"), FLinearColor::Black, -1300, 720), -800, 640), MP_EmissiveColor);
		// coverage: Principled Alpha x camera-ray Transparent mix; used by Masked / Translucent instance overrides
		UMaterialExpression* Opacity = MaskedScalar(M, LinearWhite, TEXT("Opacity"), 1.f, -800, 820);
		Connect(Opacity, MP_Opacity);
		Connect(Opacity, MP_OpacityMask);
		// ClearCoat shading model (coat weight / roughness) and Subsurface / TwoSidedFoliage (translucent lobe colour)
		Connect(ScalarParam(M, TEXT("ClearCoat"), 0.f, -800, 1000), MP_CustomData0);
		Connect(ScalarParam(M, TEXT("ClearCoatRoughness"), 0.03f, -800, 1060), MP_CustomData1);
		Connect(Mul(M, TexParam(M, TEXT("SubsurfaceTex"), false, -1300, 1180),
			VectorParam(M, TEXT("SubsurfaceColor"), FLinearColor::Black, -1300, 1120), -800, 1120), MP_SubsurfaceColor);
		break;
	}
	case ECatMasterMaterial::OpaqueTextured:
	default:
		TexturedInputs(M, 0.6f, 0.5f);
		break;
	}

	M->PostEditChange();
	UMaterialEditingLibrary::RecompileMaterial(M);
	M->MarkPackageDirty();
	UE_LOG(LogCatEditor, Display, TEXT("Built master material %s (%d)"), *AssetPath, (int32)Kind);
	return M;
}

void UCatEditorLibrary::SetInstanceOverrides(UMaterialInstanceConstant* MI, int32 BlendMode, bool bTwoSided, int32 ShadingModel, float OpacityMaskClip)
{
	if (!MI)
	{
		return;
	}
	MI->PreEditChange(nullptr);
	FMaterialInstanceBasePropertyOverrides& O = MI->BasePropertyOverrides;
	O.bOverride_BlendMode = true;
	O.BlendMode = static_cast<EBlendMode>(BlendMode);
	O.bOverride_TwoSided = true;
	O.TwoSided = bTwoSided;
	O.bOverride_ShadingModel = true;
	O.ShadingModel = static_cast<EMaterialShadingModel>(ShadingModel);
	O.bOverride_OpacityMaskClipValue = true;
	O.OpacityMaskClipValue = OpacityMaskClip;
	MI->PostEditChange();
	MI->MarkPackageDirty();
}

UTexture* UCatEditorLibrary::FindBaseColorTexture(UMaterialInterface* Source, FLinearColor& OutFactor)
{
	OutFactor = FLinearColor::White;
	if (!Source)
	{
		return nullptr;
	}
	for (const TCHAR* F : { TEXT("BaseColorFactor"), TEXT("DiffuseFactor"), TEXT("BaseColor"), TEXT("Color") })
	{
		FLinearColor C;
		if (Source->GetVectorParameterValue(FHashedMaterialParameterInfo(F), C))
		{
			OutFactor = C;
			break;
		}
	}
	for (const TCHAR* T : { TEXT("BaseColorTexture"), TEXT("DiffuseTexture"), TEXT("BaseColorTex"), TEXT("BaseColor") })
	{
		UTexture* Tex = nullptr;
		if (Source->GetTextureParameterValue(FHashedMaterialParameterInfo(T), Tex) && Tex)
		{
			return Tex;
		}
	}
	TArray<UTexture*> Used;
	Source->GetUsedTextures(Used);
	if (Used.Num() == 0)
	{
		// commandlets often have no compiled uniform expressions yet: read the sampler nodes of the graph instead
		if (const UMaterial* SM = Source->GetMaterial())
		{
			for (const TObjectPtr<UMaterialExpression>& E : SM->GetExpressions())
			{
				if (const UMaterialExpressionTextureBase* TB = Cast<UMaterialExpressionTextureBase>(E.Get()))
				{
					if (TB->Texture)
					{
						Used.AddUnique(TB->Texture);
					}
				}
			}
		}
	}
	UTexture* Fallback = nullptr;
	for (UTexture* Tex : Used)
	{
		// project textures only: plugin defaults (/InterchangeAssets/gltf/T_White_srgb, /Engine/...) are placeholders
		if (!Tex || !Tex->GetPathName().StartsWith(TEXT("/Game/")))
		{
			continue;
		}
		const FString N = Tex->GetName();
		if (N.Contains(TEXT("BaseColor")) || N.Contains(TEXT("Diffuse")) || N.Contains(TEXT("Albedo")) || N.Contains(TEXT("Color")))
		{
			return Tex;
		}
		if (!Fallback && Tex->SRGB && !N.Contains(TEXT("Normal")) && !N.Contains(TEXT("Rough")))
		{
			Fallback = Tex;
		}
	}
	return Fallback;
}

UMaterialInstanceConstant* UCatEditorLibrary::MakeInstanceFrom(UMaterialInterface* Source, UMaterialInterface* Parent, const FString& AssetPath)
{
	if (!Parent)
	{
		return nullptr;
	}
	FString Name;
	UPackage* Pkg = MakePackage(AssetPath, Name);
	UMaterialInstanceConstant* MI = FindObject<UMaterialInstanceConstant>(Pkg, *Name);
	if (!MI)
	{
		MI = NewObject<UMaterialInstanceConstant>(Pkg, *Name, RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(MI);
	}
	// Read everything from Source before touching MI: on a world rebuild without reimport the mesh slot already holds
	// this very instance, and clearing it first used to drop its texture (white shower curtain).
	FLinearColor Factor = FLinearColor::White;
	UTexture* Base = nullptr;
	UTexture* Normal = nullptr;
	UTexture* RoughTex = nullptr;
	float RoughFactor = 1.f;
	float NormalScale = 1.f;
	bool bHaveRoughFactor = false;
	if (Source)
	{
		Base = FindBaseColorTexture(Source, Factor);
		if (Source == MI || Source->GetMaterial() == Parent->GetMaterial())
		{
			// our own instance: its parameters already use the master's names
			FLinearColor Tint;
			if (Source->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColorTint")), Tint))
			{
				Factor = Tint;
			}
			// only overridden values (the master's defaults would otherwise switch the roughness texture on)
			auto Overridden = [Source](const TCHAR* N) -> UTexture*
			{
				if (const UMaterialInstance* SI = Cast<UMaterialInstance>(Source))
				{
					for (const FTextureParameterValue& V : SI->TextureParameterValues)
					{
						if (V.ParameterInfo.Name == FName(N))
						{
							return V.ParameterValue;
						}
					}
				}
				return nullptr;
			};
			Normal = Overridden(TEXT("NormalTex"));
			RoughTex = Overridden(TEXT("RoughnessTex"));
			Source->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("NormalScale")), NormalScale);
			bHaveRoughFactor = Source->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Roughness")), RoughFactor);
		}
		else
		{
			Source->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("NormalTexture")), Normal);
			Source->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("NormalScale")), NormalScale);
			Source->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("MetallicRoughnessTexture")), RoughTex);
			// untextured glTF surfaces carry their roughness only in the factor
			bHaveRoughFactor = Source->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("RoughnessFactor")), RoughFactor) || RoughTex;
		}
	}
	const bool bSourceTwoSided = Source && Source != MI && Source->IsTwoSided();
	MI->PreEditChange(nullptr);
	MI->ClearParameterValuesEditorOnly();
	MI->SetParentEditorOnly(Parent);
	if (bSourceTwoSided && !Parent->IsTwoSided())
	{
		// single-sheet cloth / panels exported doubleSided must stay visible from behind
		MI->BasePropertyOverrides.bOverride_TwoSided = true;
		MI->BasePropertyOverrides.TwoSided = true;
	}
	if (Base)
	{
		MI->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("BaseColorTex")), Base);
	}
	MI->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(TEXT("BaseColorTint")), Factor);
	if (Normal)
	{
		MI->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("NormalTex")), Normal);
		if (!FMath::IsNearlyEqual(NormalScale, 1.f))
		{
			MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("NormalScale")), NormalScale);
		}
	}
	if (RoughTex)
	{
		MI->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("RoughnessTex")), RoughTex);
		MI->SetStaticSwitchParameterValueEditorOnly(FMaterialParameterInfo(TEXT("UseRoughnessTex")), true);
	}
	if (bHaveRoughFactor)
	{
		MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Roughness")), FMath::Clamp(RoughFactor, 0.f, 1.f));
	}
	MI->PostEditChange();
	MI->MarkPackageDirty();
	return MI;
}

UMaterialParameterCollection* UCatEditorLibrary::BuildCatWorldMPC(const FString& AssetPath)
{
	FString Name;
	UPackage* Pkg = MakePackage(AssetPath, Name);
	UMaterialParameterCollection* MPC = FindObject<UMaterialParameterCollection>(Pkg, *Name);
	if (!MPC)
	{
		MPC = NewObject<UMaterialParameterCollection>(Pkg, *Name, RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(MPC);
	}
	MPC->PreEditChange(nullptr);
	auto EnsureScalar = [MPC](FName N, float V)
	{
		for (const FCollectionScalarParameter& P : MPC->ScalarParameters)
		{
			if (P.ParameterName == N)
			{
				return;
			}
		}
		FCollectionScalarParameter P;
		P.ParameterName = N;
		P.DefaultValue = V;
		MPC->ScalarParameters.Add(P);
	};
	auto EnsureVector = [MPC](FName N, const FLinearColor& V)
	{
		for (const FCollectionVectorParameter& P : MPC->VectorParameters)
		{
			if (P.ParameterName == N)
			{
				return;
			}
		}
		FCollectionVectorParameter P;
		P.ParameterName = N;
		P.DefaultValue = V;
		MPC->VectorParameters.Add(P);
	};
	EnsureScalar(TEXT("WindTime"), 0.f);
	EnsureScalar(TEXT("GrassHeight"), 1.f);
	for (int32 I = 0; I < 3; ++I)
	{
		EnsureVector(FName(*FString::Printf(TEXT("CatPos%d"), I)), FLinearColor(0, 0, -100000.f, 0.f));
	}
	MPC->PostEditChange();
	MPC->MarkPackageDirty();
	return MPC;
}

AVolume* UCatEditorLibrary::SpawnBoxVolume(TSubclassOf<AVolume> VolumeClass, FVector Center, FVector Extent, const FString& Label)
{
	if (!GEditor || !*VolumeClass)
	{
		return nullptr;
	}
	UWorld* World = GEditor->GetEditorWorldContext().World();
	FActorSpawnParameters P;
	P.Name = MakeUniqueObjectName(World->PersistentLevel, VolumeClass, FName(*Label));
	AVolume* V = World->SpawnActor<AVolume>(VolumeClass, FTransform(Center), P);
	if (!V)
	{
		return nullptr;
	}
	UCubeBuilder* Builder = NewObject<UCubeBuilder>();
	Builder->X = Extent.X * 2.f;
	Builder->Y = Extent.Y * 2.f;
	Builder->Z = Extent.Z * 2.f;
	UActorFactory::CreateBrushForVolumeActor(V, Builder);
	V->SetActorLabel(Label);
	V->PostEditChange();
	return V;
}

namespace CatCollision
{
	// LOD0 triangle soup from the mesh description (always available in the editor). Triangles of polygon groups
	// whose material slot name contains an excluded keyword are skipped, unless that would leave nothing.
	static void GatherLOD0(UStaticMesh* Mesh, TArray<FVector3f>& OutVerts, TArray<uint32>& OutIndices, const TArray<FString>& ExcludeKeywords, int32& OutExcludedGroups)
	{
		OutExcludedGroups = 0;
		const FMeshDescription* MD = Mesh->GetMeshDescription(0);
		if (!MD)
		{
			return;
		}
		FStaticMeshConstAttributes Attr(*MD);
		TVertexAttributesConstRef<FVector3f> Positions = Attr.GetVertexPositions();
		TPolygonGroupAttributesConstRef<FName> SlotNames = Attr.GetPolygonGroupMaterialSlotNames();
		TSet<FPolygonGroupID> Excluded;
		int32 NumGroups = 0;
		for (const FPolygonGroupID G : MD->PolygonGroups().GetElementIDs())
		{
			++NumGroups;
			const FString Slot = SlotNames[G].ToString();
			for (const FString& K : ExcludeKeywords)
			{
				if (!K.IsEmpty() && Slot.Contains(K, ESearchCase::IgnoreCase))
				{
					Excluded.Add(G);
					break;
				}
			}
		}
		if (Excluded.Num() >= NumGroups)
		{
			Excluded.Reset(); // all foliage: keep everything rather than produce no collision
		}
		OutExcludedGroups = Excluded.Num();
		TMap<FVertexID, uint32> Remap;
		for (const FTriangleID T : MD->Triangles().GetElementIDs())
		{
			if (Excluded.Contains(MD->GetTrianglePolygonGroup(T)))
			{
				continue;
			}
			TArrayView<const FVertexID> TV = MD->GetTriangleVertices(T);
			for (int32 C = 0; C < 3; ++C)
			{
				uint32* Idx = Remap.Find(TV[C]);
				OutIndices.Add(Idx ? *Idx : Remap.Add(TV[C], OutVerts.Add(Positions[TV[C]])));
			}
		}
	}
}

int32 UCatEditorLibrary::SetMaterialSectionsCastShadow(UStaticMesh* Mesh, const TArray<int32>& MaterialIndices, bool bCastShadow)
{
	const FStaticMeshRenderData* RD = Mesh ? Mesh->GetRenderData() : nullptr;
	if (!RD || RD->LODResources.Num() == 0)
	{
		return 0;
	}
	Mesh->Modify();
	int32 Changed = 0;
	const FStaticMeshLODResources& LOD = RD->LODResources[0];
	for (int32 S = 0; S < LOD.Sections.Num(); ++S)
	{
		if (!MaterialIndices.Contains(LOD.Sections[S].MaterialIndex))
		{
			continue;
		}
		FMeshSectionInfo Info = Mesh->GetSectionInfoMap().Get(0, S);
		if (Info.bCastShadow != bCastShadow || Info.bAffectDistanceFieldLighting != bCastShadow)
		{
			Info.bCastShadow = bCastShadow;
			Info.bAffectDistanceFieldLighting = bCastShadow;
			Mesh->GetSectionInfoMap().Set(0, S, Info);
			++Changed;
		}
	}
	if (Changed > 0)
	{
		Mesh->Build(true);
		Mesh->MarkPackageDirty();
	}
	return Changed;
}

bool UCatEditorLibrary::SetMaxLumenMeshCards(UStaticMesh* Mesh, int32 Cards)
{
	if (!Mesh)
	{
		return false;
	}
	Cards = FMath::Clamp(Cards, 0, 32);
	bool bChanged = false;
	for (int32 L = 0; L < Mesh->GetNumSourceModels(); ++L)
	{
		FStaticMeshSourceModel& SrcModel = Mesh->GetSourceModel(L);
		if (SrcModel.BuildSettings.MaxLumenMeshCards != Cards)
		{
			if (!bChanged)
			{
				Mesh->Modify();
			}
			SrcModel.BuildSettings.MaxLumenMeshCards = Cards;
			bChanged = true;
		}
	}
	if (bChanged)
	{
		Mesh->Build(true);
		Mesh->MarkPackageDirty();
	}
	return bChanged;
}

int32 UCatEditorLibrary::SetMaterials(UStaticMesh* Mesh, const TArray<int32>& MaterialIndices, const TArray<UMaterialInterface*>& Materials)
{
	if (!Mesh || MaterialIndices.Num() != Materials.Num())
	{
		return 0;
	}
	TArray<FStaticMaterial>& Static = Mesh->GetStaticMaterials();
	// as SetMaterial: the mesh descriptions are loaded before the change
	for (int32 L = 0; L < Mesh->GetNumSourceModels(); ++L)
	{
		Mesh->GetMeshDescription(L);
	}
	FProperty* ChangedProperty = FindFProperty<FProperty>(UStaticMesh::StaticClass(), UStaticMesh::GetStaticMaterialsName());
	check(ChangedProperty);
	Mesh->PreEditChange(ChangedProperty);
	int32 Set = 0;
	for (int32 I = 0; I < MaterialIndices.Num(); ++I)
	{
		const int32 Index = MaterialIndices[I];
		UMaterialInterface* NewMaterial = Materials[I];
		if (!Static.IsValidIndex(Index))
		{
			continue;
		}
		Static[Index].MaterialInterface = NewMaterial;
		++Set;
		if (!NewMaterial)
		{
			continue;
		}
		// SetMaterial's slot-name defaults
		if (Static[Index].MaterialSlotName == NAME_None)
		{
			Static[Index].MaterialSlotName = NewMaterial->GetFName();
		}
		if (Static[Index].ImportedMaterialSlotName == NAME_None)
		{
			auto IsUnique = [&Static, Index](const FName TestName)
			{
				for (int32 M = 0; M < Static.Num(); ++M)
				{
					if (M != Index && Static[M].ImportedMaterialSlotName == TestName)
					{
						return false;
					}
				}
				return true;
			};
			FString SlotName = NewMaterial->GetName();
			for (int32 Counter = 1; !IsUnique(FName(*SlotName)); ++Counter)
			{
				SlotName = NewMaterial->GetName() + TEXT("_") + FString::FromInt(Counter);
			}
			Static[Index].ImportedMaterialSlotName = FName(*SlotName);
		}
	}
	FPropertyChangedEvent PropertyUpdateStruct(ChangedProperty);
	Mesh->PostEditChangeProperty(PropertyUpdateStruct);
	if (Mesh->GetBodySetup())
	{
		Mesh->GetBodySetup()->CreatePhysicsMeshes();
	}
	Mesh->MarkPackageDirty();
	return Set;
}

FString UCatEditorLibrary::SetComplexAsSimple(UStaticMesh* Mesh, bool bEnable)
{
	if (!Mesh)
	{
		return TEXT("null mesh");
	}
	Mesh->Modify();
	int32 InfoDisabled = 0;
	int32 RenderDisabled = 0;
	int32 NumSections = 0;
	if (const FStaticMeshRenderData* RD = Mesh->GetRenderData(); RD && RD->LODResources.Num() > 0)
	{
		const FStaticMeshLODResources& LOD = RD->LODResources[0];
		NumSections = LOD.Sections.Num();
		for (int32 S = 0; S < NumSections; ++S)
		{
			RenderDisabled += LOD.Sections[S].bEnableCollision ? 0 : 1;
			FMeshSectionInfo Info = Mesh->GetSectionInfoMap().Get(0, S);
			if (!Info.bEnableCollision)
			{
				Info.bEnableCollision = true;
				Mesh->GetSectionInfoMap().Set(0, S, Info);
				++InfoDisabled;
			}
		}
	}
	bool bRebuild = InfoDisabled > 0 || RenderDisabled > 0;
	if (Mesh->LODForCollision != 0)
	{
		Mesh->LODForCollision = 0;
		bRebuild = true;
	}
	if (bRebuild)
	{
		Mesh->Build(true);
	}
	Mesh->CreateBodySetup();
	UBodySetup* BS = Mesh->GetBodySetup();
	BS->Modify();
	BS->CollisionTraceFlag = bEnable ? CTF_UseComplexAsSimple : CTF_UseDefault;
	// Imported architecture is not guaranteed to be closed or consistently wound.
	BS->bDoubleSidedGeometry = true;
	BS->InvalidatePhysicsData();
	BS->CreatePhysicsMeshes();
	Mesh->MarkPackageDirty();
	return FString::Printf(TEXT("sections=%d info_off=%d render_off=%d rebuilt=%d has_tri=%d trimeshes=%d"),
		NumSections, InfoDisabled, RenderDisabled, bRebuild ? 1 : 0, Mesh->ContainsPhysicsTriMeshData(true) ? 1 : 0,
		BS->TriMeshGeometries.Num());
}

FString UCatEditorLibrary::SetSimpleCollision(UStaticMesh* Mesh, bool bConvex, int32 MaxHulls, const TArray<FString>& ExcludeMaterialKeywords)
{
	if (!Mesh)
	{
		return TEXT("null mesh");
	}
	Mesh->Modify();
	Mesh->CreateBodySetup();
	UBodySetup* BS = Mesh->GetBodySetup();
	BS->Modify();
	BS->RemoveSimpleCollision();
	TArray<FVector3f> Verts;
	TArray<uint32> Indices;
	int32 ExcludedGroups = 0;
	CatCollision::GatherLOD0(Mesh, Verts, Indices, ExcludeMaterialKeywords, ExcludedGroups);
	if (bConvex && Verts.Num() >= 4 && Indices.Num() >= 3)
	{
		DecomposeMeshToHulls(BS, Verts, Indices, (uint32)FMath::Clamp(MaxHulls, 1, 16), 24);
	}
	if (BS->AggGeom.ConvexElems.Num() == 0)
	{
		// bounds of the collision geometry (without excluded foliage); the render bounds if there is none
		FBox B(ForceInit);
		for (const FVector3f& V : Verts)
		{
			B += FVector(V);
		}
		if (!B.IsValid)
		{
			B = Mesh->GetBoundingBox();
		}
		const FVector Size = B.GetSize().ComponentMax(FVector(0.5));
		FKBoxElem Box(Size.X, Size.Y, Size.Z);
		Box.Center = B.GetCenter();
		BS->AggGeom.BoxElems.Add(Box);
	}
	BS->CollisionTraceFlag = CTF_UseDefault;
	BS->InvalidatePhysicsData();
	BS->CreatePhysicsMeshes();
	// Keep the hand-built collision through later mesh rebuilds.
	Mesh->SetCustomizedCollision(true);
	Mesh->MarkPackageDirty();
	return FString::Printf(TEXT("convex=%d box=%d excluded_sections=%d"), BS->AggGeom.ConvexElems.Num(), BS->AggGeom.BoxElems.Num(), ExcludedGroups);
}

UGroomAsset* UCatEditorLibrary::ImportCatFur(const FString& FurFile, const FString& AssetPath, UMaterialInterface* Material)
{
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *FurFile) || Bytes.Num() < 16 || FMemory::Memcmp(Bytes.GetData(), "CATFUR01", 8) != 0)
	{
		UE_LOG(LogCatEditor, Error, TEXT("ImportCatFur: %s is not a CATFUR01 file"), *FurFile);
		return nullptr;
	}
	uint32 NumCurves = 0, NumPoints = 0;
	FMemory::Memcpy(&NumCurves, Bytes.GetData() + 8, 4);
	FMemory::Memcpy(&NumPoints, Bytes.GetData() + 12, 4);
	const int64 Expected = 16 + int64(NumCurves) * (4 + 8 + 4) + int64(NumPoints) * (12 + 4 + 12);
	if (NumCurves == 0 || Bytes.Num() != Expected)
	{
		UE_LOG(LogCatEditor, Error, TEXT("ImportCatFur: %s has %d bytes, expected %lld for %u curves / %u points"), *FurFile, Bytes.Num(), Expected, NumCurves, NumPoints);
		return nullptr;
	}
	const uint8* Cur = Bytes.GetData() + 16;
	auto Take = [&Cur](int64 N) { const uint8* P = Cur; Cur += N; return P; };
	const uint32* Counts = reinterpret_cast<const uint32*>(Take(4 * int64(NumCurves)));
	const float* Pos = reinterpret_cast<const float*>(Take(12 * int64(NumPoints)));
	const float* Width = reinterpret_cast<const float*>(Take(4 * int64(NumPoints)));
	const float* Col = reinterpret_cast<const float*>(Take(12 * int64(NumPoints)));
	const float* UV = reinterpret_cast<const float*>(Take(8 * int64(NumCurves)));
	const int32* Clump = reinterpret_cast<const int32*>(Take(4 * int64(NumCurves)));

	FHairDescription Desc;
	Desc.StrandAttributes().RegisterAttribute<int>(HairAttribute::Strand::VertexCount);
	Desc.StrandAttributes().RegisterAttribute<FVector2f>(HairAttribute::Strand::RootUV);
	Desc.StrandAttributes().RegisterAttribute<int>(HairAttribute::Strand::ClumpID);
	Desc.VertexAttributes().RegisterAttribute<FVector3f>(HairAttribute::Vertex::Position);
	Desc.VertexAttributes().RegisterAttribute<float>(HairAttribute::Vertex::Width);
	Desc.VertexAttributes().RegisterAttribute<FVector3f>(HairAttribute::Vertex::Color);
	TStrandAttributesRef<int> SCount = Desc.StrandAttributes().GetAttributesRef<int>(HairAttribute::Strand::VertexCount);
	TStrandAttributesRef<FVector2f> SUV = Desc.StrandAttributes().GetAttributesRef<FVector2f>(HairAttribute::Strand::RootUV);
	TStrandAttributesRef<int> SClump = Desc.StrandAttributes().GetAttributesRef<int>(HairAttribute::Strand::ClumpID);
	TVertexAttributesRef<FVector3f> VPos = Desc.VertexAttributes().GetAttributesRef<FVector3f>(HairAttribute::Vertex::Position);
	TVertexAttributesRef<float> VWidth = Desc.VertexAttributes().GetAttributesRef<float>(HairAttribute::Vertex::Width);
	TVertexAttributesRef<FVector3f> VCol = Desc.VertexAttributes().GetAttributesRef<FVector3f>(HairAttribute::Vertex::Color);
	int64 V = 0;
	for (uint32 C = 0; C < NumCurves; ++C)
	{
		const FStrandID S = Desc.AddStrand();
		SCount[S] = int(Counts[C]);
		SUV[S] = FVector2f(UV[2 * C], UV[2 * C + 1]);
		SClump[S] = Clump[C];
		for (uint32 K = 0; K < Counts[C]; ++K, ++V)
		{
			if (V >= int64(NumPoints))
			{
				UE_LOG(LogCatEditor, Error, TEXT("ImportCatFur: %s curve counts exceed %u points"), *FurFile, NumPoints);
				return nullptr;
			}
			const FVertexID VID = Desc.AddVertex();
			VPos[VID] = FVector3f(Pos[3 * V], Pos[3 * V + 1], Pos[3 * V + 2]);
			VWidth[VID] = Width[V];
			VCol[VID] = FVector3f(Col[3 * V], Col[3 * V + 1], Col[3 * V + 2]);
		}
	}

	FString Name;
	UPackage* Pkg = MakePackage(AssetPath, Name);
	UGroomAsset* Existing = FindObject<UGroomAsset>(Pkg, *Name);
	if (Existing)
	{
		Existing->SetNumGroup(0);
	}
	UGroomImportOptions* Options = NewObject<UGroomImportOptions>();
	// no imported guides: generate them from the strands (they only drive interpolation; there is no simulation)
	FHairGroupsInterpolation Interp;
	Interp.InterpolationSettings.GuideType = EGroomGuideType::Generated;
	Interp.InterpolationSettings.HairToGuideDensity = 0.02f;
	Options->InterpolationSettings.Init(Interp, 1);
	FHairImportContext Ctx(Options, Pkg, UGroomAsset::StaticClass(), FName(*Name), RF_Public | RF_Standalone | RF_Transactional);
	UGroomAsset* Groom = FHairStrandsImporter::ImportHair(Ctx, Desc, Existing);
	if (!Groom)
	{
		UE_LOG(LogCatEditor, Error, TEXT("ImportCatFur: the groom importer rejected %s"), *FurFile);
		return nullptr;
	}
	if (!Existing)
	{
		FAssetRegistryModule::AssetCreated(Groom);
	}
	Groom->Modify();
	const FName Slot(TEXT("Fur"));
	TArray<FHairGroupsMaterial> Mats;
	FHairGroupsMaterial& GM = Mats.AddDefaulted_GetRef();
	GM.SlotName = Slot;
	GM.Material = Material;
	Groom->SetHairGroupsMaterials(Mats);
	TArray<FHairGroupsRendering> Rendering = Groom->GetHairGroupsRendering();
	for (FHairGroupsRendering& R : Rendering)
	{
		R.MaterialSlotName = Slot;
		R.ShadowSettings.bUseHairRaytracingGeometry = true;
	}
	Groom->SetHairGroupsRendering(Rendering);
	TArray<FHairGroupsPhysics> Physics = Groom->GetHairGroupsPhysics();
	for (FHairGroupsPhysics& Ph : Physics)
	{
		Ph.SolverSettings.EnableSimulation = false;
	}
	Groom->SetHairGroupsPhysics(Physics);
	Groom->PostEditChange();
	Groom->MarkPackageDirty();
	UE_LOG(LogCatEditor, Display, TEXT("ImportCatFur: %s -> %s (%u curves, %u points)"), *FurFile, *AssetPath, NumCurves, NumPoints);
	return Groom;
}

UGroomBindingAsset* UCatEditorLibrary::BindCatFur(UGroomAsset* Groom, USkeletalMesh* Mesh, const FString& AssetPath)
{
	if (!Groom || !Mesh)
	{
		return nullptr;
	}
	UGroomBindingAsset* Binding = UGroomBlueprintLibrary::CreateNewGroomBindingAssetWithPath(AssetPath, Groom, Mesh, 100, nullptr, 0);
	if (!Binding)
	{
		UE_LOG(LogCatEditor, Error, TEXT("BindCatFur: could not bind %s to %s"), *Groom->GetName(), *Mesh->GetName());
		return nullptr;
	}
	Binding->MarkPackageDirty();
	UE_LOG(LogCatEditor, Display, TEXT("BindCatFur: %s -> %s at %s"), *Groom->GetName(), *Mesh->GetName(), *AssetPath);
	return Binding;
}

UCatProfileDataAsset* UCatEditorLibrary::BuildCatProfile(ECatId Cat, const FString& AssetPath, USkeletalMesh* Mesh, const TArray<UAnimSequence*>& Anims, const FString& AnimationFolder)
{
	FString Name;
	UPackage* Pkg = MakePackage(AssetPath, Name);
	UCatProfileDataAsset* P = FindObject<UCatProfileDataAsset>(Pkg, *Name);
	if (!P)
	{
		P = NewObject<UCatProfileDataAsset>(Pkg, *Name, RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(P);
	}
	P->Modify();
	P->CatId = Cat;
	P->DisplayName = FText::FromString(CatClips::CatDisplayName(Cat));
	P->Mesh = Mesh;
	P->AnimationFolder = AnimationFolder;
	P->Clips.Reset();
	for (int32 I = 0; I < (int32)ECatClip::MAX; ++I)
	{
		const FString ClipName = CatClips::Name((ECatClip)I);
		UAnimSequence* Best = nullptr;
		for (UAnimSequence* A : Anims)
		{
			if (!A)
			{
				continue;
			}
			const FString N = A->GetName();
			// exact, or Interchange-decorated: "<mesh><Clip>" (glTF animation imports), "<mesh>_Anim_<Clip>", "<Clip>_1"
			if (N == ClipName || N.EndsWith(ClipName) || N.StartsWith(ClipName + TEXT("_")) || N.Contains(TEXT("_") + ClipName + TEXT("_")))
			{
				if (!Best || N.Len() < Best->GetName().Len())
				{
					Best = A;
				}
			}
		}
		if (Best)
		{
			P->Clips.Add(FName(*ClipName), Best);
		}
	}
	UCatProfileDataAsset::ApplyBuiltInPersonality(P);
	P->MarkPackageDirty();
	UE_LOG(LogCatEditor, Display, TEXT("Profile %s: %d/%d clips"), *AssetPath, P->Clips.Num(), (int32)ECatClip::MAX);
	return P;
}

FVector UCatEditorLibrary::GetRefPoseBoneLocation(USkeletalMesh* Mesh, FName Bone)
{
	if (!Mesh)
	{
		return FVector::ZeroVector;
	}
	const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
	int32 Idx = Ref.FindBoneIndex(Bone);
	if (Idx == INDEX_NONE)
	{
		return FVector::ZeroVector;
	}
	FTransform T = FTransform::Identity;
	while (Idx != INDEX_NONE)
	{
		T = T * Ref.GetRefBonePose()[Idx];
		Idx = Ref.GetParentIndex(Idx);
	}
	return T.GetLocation();
}

void UCatEditorLibrary::GetSkeletalMeshBounds(USkeletalMesh* Mesh, FVector& OutMin, FVector& OutMax)
{
	OutMin = OutMax = FVector::ZeroVector;
	if (Mesh)
	{
		const FBox B = Mesh->GetImportedBounds().GetBox();
		OutMin = B.Min;
		OutMax = B.Max;
	}
}

int32 UCatEditorLibrary::SetSkeletalSlotFlags(USkeletalMesh* Mesh, int32 SlotIndex, bool bCastShadow, bool bVisibleInRayTracing)
{
	FSkeletalMeshModel* Model = Mesh ? Mesh->GetImportedModel() : nullptr;
	if (!Model)
	{
		return 0;
	}
	int32 N = 0;
	Mesh->PreEditChange(nullptr);
	for (FSkeletalMeshLODModel& LM : Model->LODModels)
	{
		for (FSkelMeshSection& S : LM.Sections)
		{
			if (S.MaterialIndex != SlotIndex)
			{
				continue;
			}
			S.bCastShadow = bCastShadow;
			S.bVisibleInRayTracing = bVisibleInRayTracing;
			// the user section data is what survives the next mesh build
			FSkelMeshSourceSectionUserData& U = LM.UserSectionsData.FindOrAdd(S.OriginalDataSectionIndex);
			U.bCastShadow = bCastShadow;
			U.bVisibleInRayTracing = bVisibleInRayTracing;
			++N;
		}
	}
	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();
	return N;
}

bool UCatEditorLibrary::SaveAllDirty()
{
	return UEditorLoadingAndSavingUtils::SaveDirtyPackages(false, true);
}

int32 UCatEditorLibrary::SetMeshLods(UStaticMesh* Mesh, const TArray<UStaticMesh*>& Lods, const TArray<float>& ScreenSizes)
{
	if (!Mesh || ScreenSizes.Num() != Lods.Num() + 1 || !Mesh->IsMeshDescriptionValid(0))
	{
		UE_LOG(LogTemp, Error, TEXT("SetMeshLods: bad arguments for %s"), Mesh ? *Mesh->GetName() : TEXT("null"));
		return -1;
	}
	for (UStaticMesh* L : Lods)
	{
		if (!L || L == Mesh || !L->GetMeshDescription(0))
		{
			UE_LOG(LogTemp, Error, TEXT("SetMeshLods: %s has an invalid LOD mesh"), *Mesh->GetName());
			return -1;
		}
	}
	Mesh->Modify();
	Mesh->SetNumSourceModels(1 + Lods.Num());
	const FMeshBuildSettings Build = Mesh->GetSourceModel(0).BuildSettings;
	for (int32 i = 0; i < Lods.Num(); ++i)
	{
		const int32 Lod = i + 1;
		FStaticMeshSourceModel& Src = Mesh->GetSourceModel(Lod);
		Src.BuildSettings = Build;
		Src.ReductionSettings = FMeshReductionSettings();
		Src.ReductionSettings.BaseLODModel = Lod;
		const FMeshDescription* From = Lods[i]->GetMeshDescription(0);
		const int32 Sections = From->PolygonGroups().Num();
		Mesh->CreateMeshDescription(Lod, *From);
		Mesh->CommitMeshDescription(Lod);
		// every section of this LOD draws slot 0 (the patch material)
		for (int32 s = 0; s < Sections; ++s)
		{
			FMeshSectionInfo Info = Mesh->GetSectionInfoMap().Get(Lod, s);
			Info.MaterialIndex = 0;
			Mesh->GetSectionInfoMap().Set(Lod, s, Info);
		}
	}
	Mesh->SetAutoComputeLODScreenSize(false);
	for (int32 i = 0; i < ScreenSizes.Num(); ++i)
	{
		Mesh->GetSourceModel(i).ScreenSize.Default = ScreenSizes[i];
	}
	Mesh->Build();
	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();
	return Mesh->GetNumSourceModels();
}
