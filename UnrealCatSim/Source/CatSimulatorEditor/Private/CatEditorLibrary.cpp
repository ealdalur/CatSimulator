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
#include "Engine/TextureCube.h"
#include "Materials/MaterialExpressionThinTranslucentMaterialOutput.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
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
		// Per-blade colour (UV1.x blade id) from the source's four blade materials, in their face-count proportions
		// (Lush 33 %, Meadow 26 %, Olive 21 %, Straw 20 %), with a small per-tuft brightness variation.
		UMaterialExpressionPerInstanceRandom* Rnd = NewExpr<UMaterialExpressionPerInstanceRandom>(M, -1000, -300);
		UMaterialExpressionTextureCoordinate* BladeUV = NewExpr<UMaterialExpressionTextureCoordinate>(M, -1000, -380);
		BladeUV->CoordinateIndex = 1;
		const FString Pick = TEXT(
			"float r = UV.x;\n"
			"float3 c = r < 0.33 ? C0.rgb : (r < 0.59 ? C1.rgb : (r < 0.80 ? C2.rgb : C3.rgb));\n"
			"return c * (0.88 + 0.24 * R);");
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
			{ TEXT("Height"), ScalarParam(M, TEXT("TuftHeight"), 12.f, -1200, 360) },
			{ TEXT("T"), MPC ? (UMaterialExpression*)MpcParam(M, MPC, TEXT("WindTime"), -1200, 440) : (UMaterialExpression*)NewExpr<UMaterialExpressionTime>(M, -1200, 440) },
		};
		for (int32 I = 0; I < 3; ++I)
		{
			const FName P(*FString::Printf(TEXT("CatPos%d"), I));
			In.Add({ P, MPC ? (UMaterialExpression*)MpcParam(M, MPC, P, -1200, 520 + I * 80) : (UMaterialExpression*)Color(M, FLinearColor(0, 0, -100000.f), -1200, 520 + I * 80) });
		}
		const FString Bend = TEXT(
			"float h = saturate((WP.z - Pivot.z) / max(Height, 1.0));\n"
			"float w = h * h;\n"
			"float ph = dot(Pivot.xy, float2(0.013, 0.011));\n"
			"float2 wind = float2(sin(T * 1.7 + ph) + 0.35 * sin(T * 3.9 + ph * 2.3), cos(T * 1.3 + ph * 1.7)) * 1.4;\n"
			"float3 off = float3(wind * w, 0.0);\n"
			"float4 cs[3] = { CatPos0, CatPos1, CatPos2 };\n"
			"for (int i = 0; i < 3; ++i)\n"
			"{\n"
			"    float2 d = Pivot.xy - cs[i].xy;\n"
			"    float dist = length(d);\n"
			"    float r = max(cs[i].w, 1.0);\n"
			"    float k = saturate(1.0 - dist / r) * step(abs(Pivot.z - cs[i].z), 60.0);\n"
			"    float2 dir = dist > 0.01 ? d / dist : float2(1.0, 0.0);\n"
			"    off.xy += dir * k * 9.0 * w;\n"
			"    off.z -= k * Height * 0.55 * w;\n"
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

bool UCatEditorLibrary::SaveAllDirty()
{
	return UEditorLoadingAndSavingUtils::SaveDirtyPackages(false, true);
}
