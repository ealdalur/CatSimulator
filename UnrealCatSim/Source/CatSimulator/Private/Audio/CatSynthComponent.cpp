#include "CatSynthComponent.h"
#include "CatDSP.h"
#include "Sound/SoundGenerator.h"
#include "Sound/SoundAttenuation.h"

using namespace CatDSP;

namespace CatAudio
{
	void ApplyWorldAttenuation(USynthComponent* Synth, float FalloffDistance, float InnerRadius)
	{
		Synth->bAllowSpatialization = true;
		Synth->bOverrideAttenuation = true;
		FSoundAttenuationSettings& A = Synth->AttenuationOverrides;
		A.bAttenuate = true;
		A.bSpatialize = true;
		A.AttenuationShape = EAttenuationShape::Sphere;
		A.AttenuationShapeExtents = FVector(InnerRadius, 0.f, 0.f);
		A.FalloffDistance = FalloffDistance;
		A.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		A.dBAttenuationAtMax = -48.f;
		A.bAttenuateWithLPF = true;
		A.LPFRadiusMin = InnerRadius + FalloffDistance * 0.35f;
		A.LPFRadiusMax = InnerRadius + FalloffDistance;
		A.LPFFrequencyAtMin = 20000.f;
		A.LPFFrequencyAtMax = 3500.f;
		// occlusion by walls / doors
		A.bEnableOcclusion = true;
		A.OcclusionTraceChannel = ECC_Visibility;
		A.OcclusionLowPassFilterFrequency = 1200.f;
		A.OcclusionVolumeAttenuation = 0.4f;
		A.OcclusionInterpolationTime = 0.12f;
		A.bUseComplexCollisionForOcclusion = false;
		// rooms (AudioVolumes with reverb) + distance-driven reverb send
		A.bEnableReverbSend = true;
		A.ReverbSendMethod = EReverbSendMethod::Linear;
		A.ReverbWetLevelMin = 0.15f;
		A.ReverbWetLevelMax = 0.6f;
		A.ReverbDistanceMin = InnerRadius;
		A.ReverbDistanceMax = InnerRadius + FalloffDistance;
		A.bEnableListenerFocus = false;
	}
}

namespace
{
	enum class EEv : uint8 { Voice, Footstep };

	struct FVoiceEvent
	{
		bool bActive = false;
		EEv Kind = EEv::Voice;
		ECatVoice Voice = ECatVoice::Meow;
		ECatSurface Surface = ECatSurface::Default;
		float T = 0.f;
		float Dur = 0.5f;
		float Amp = 1.f;
		float Var = 1.f; // per-event random variation
		FSVF F1, F2, F3, F4;
		FSaw Osc;
		FSine S1, S2;
		FMode M1, M2, M3;
		int32 Counter = 0;
	};
}

class FCatVoiceGenerator : public ISoundGenerator
{
public:
	FCatVoiceGenerator(float InFs, float InPitch, float InBright, float InDepth, uint32 Seed)
		: Fs(InFs > 0.f ? InFs : 48000.f), Pitch(InPitch), Bright(InBright), Depth(InDepth), Rng(Seed)
	{
		PurrLP.Set(380.f, Fs);
		PurrBody.Set(140.f, 0.9f, Fs);
	}

	void Post(TFunction<void()>&& Cmd) { SynthCommand(MoveTemp(Cmd)); }

	void Configure(float P, float B, float D) { Pitch = P; Bright = B; Depth = D; }
	void SetPurr(float L) { PurrTarget = FMath::Clamp(L, 0.f, 1.f); }

	void Start(EEv Kind, ECatVoice V, ECatSurface S, float Intensity)
	{
		FVoiceEvent* E = nullptr;
		float Oldest = -1.f;
		for (FVoiceEvent& X : Events)
		{
			if (!X.bActive) { E = &X; break; }
			if (X.T > Oldest) { Oldest = X.T; E = &X; }
		}
		*E = FVoiceEvent();
		E->bActive = true;
		E->Kind = Kind;
		E->Voice = V;
		E->Surface = S;
		E->Amp = FMath::Clamp(Intensity, 0.05f, 1.5f);
		E->Var = 0.92f + 0.16f * Rng.Uni();
		if (Kind == EEv::Footstep)
		{
			E->Dur = 0.12f;
			switch (S)
			{
			case ECatSurface::WoodLVP: E->F1.Set(900.f * E->Var, 0.7f, Fs); E->M1.Set(230.f * E->Var, 0.015f, 1.f, Fs); break;
			case ECatSurface::Tile:
			case ECatSurface::Quartz: E->F1.Set(2600.f * E->Var, 0.8f, Fs); E->M1.Set(1800.f * E->Var, 0.01f, 1.f, Fs); break;
			case ECatSurface::RugPlush:
			case ECatSurface::Fabric: E->F1.Set(420.f * E->Var, 0.6f, Fs); E->Dur = 0.08f; break;
			case ECatSurface::LawnGrass: E->F1.Set(4200.f * E->Var, 0.7f, Fs); E->Dur = 0.14f; break;
			case ECatSurface::Concrete: E->F1.Set(1500.f * E->Var, 0.9f, Fs); E->M1.Set(380.f, 0.01f, 1.f, Fs); break;
			case ECatSurface::Metal:
				E->F1.Set(3000.f, 0.8f, Fs);
				E->M1.Set(850.f * E->Var, 0.18f, 1.f, Fs); E->M2.Set(1370.f * E->Var, 0.12f, 0.7f, Fs); E->M3.Set(2210.f * E->Var, 0.08f, 0.5f, Fs);
				E->Dur = 0.3f; break;
			default: E->F1.Set(900.f, 0.7f, Fs); E->M1.Set(230.f, 0.015f, 1.f, Fs); break;
			}
			return;
		}
		switch (V)
		{
		case ECatVoice::Meow: E->Dur = 0.62f * E->Var; break;
		case ECatVoice::Chirp: E->Dur = 0.15f; break;
		case ECatVoice::Trill: E->Dur = 0.42f; break;
		case ECatVoice::PurrStart: E->Dur = 0.3f; break;
		case ECatVoice::TagYoureIt: E->Dur = 0.34f; break;
		case ECatVoice::Hiss: E->Dur = 0.45f + 0.35f * FMath::Clamp(Intensity, 0.f, 1.f); E->F1.Set(5200.f, 0.9f, Fs); E->F2.Set(2400.f, 0.7f, Fs); break;
		case ECatVoice::Yowl: E->Dur = 1.05f * E->Var; break;
		case ECatVoice::DefeatYowl: E->Dur = 0.95f; break;
		case ECatVoice::Bap: E->Dur = 0.1f; E->F1.Set(1300.f, 0.7f, Fs); E->M1.Set(165.f * E->Var, 0.03f, 1.f, Fs); break;
		case ECatVoice::Whoosh: E->Dur = 0.3f; break;
		case ECatVoice::Sniff: E->Dur = 0.42f; E->F1.Set(2600.f, 2.f, Fs); break;
		case ECatVoice::LandThump: E->Dur = 0.12f; E->F1.Set(600.f, 0.7f, Fs); E->M1.Set(90.f, 0.05f, 1.f, Fs); break;
		default: E->Dur = 0.4f; break;
		}
	}

	virtual int32 GetDesiredNumSamplesToRenderPerCallback() const override { return 512; }

	virtual int32 OnGenerateAudio(float* Out, int32 N) override
	{
		const float Dt = 1.f / Fs;
		for (int32 I = 0; I < N; ++I)
		{
			float Y = 0.f;
			for (FVoiceEvent& E : Events)
			{
				if (E.bActive)
				{
					Y += Render(E);
					E.T += Dt;
					if (E.T >= E.Dur)
					{
						E.bActive = false;
					}
				}
			}
			Y += RenderPurr(Dt);
			Out[I] = SoftClip(Y * 0.8f);
		}
		return N;
	}

private:
	/** Glottal source through 3 moving formants. */
	float Vocal(FVoiceEvent& E, float F0, float Fm1, float Fm2, float Fm3, float Env, float Breath)
	{
		if ((E.Counter++ & 31) == 0)
		{
			const float BrightQ = 6.f + 6.f * Bright;
			E.F1.Set(Fm1, BrightQ * 0.8f, Fs);
			E.F2.Set(Fm2, BrightQ, Fs);
			E.F3.Set(Fm3, BrightQ * 1.2f, Fs);
		}
		const float Src = E.Osc.Next(F0, Fs) * 0.7f + Rng.Bi() * Breath;
		const float V = E.F1.BP(Src) * 1.0f + E.F2.BP(Src) * (0.55f + 0.3f * Bright) + E.F3.BP(Src) * 0.22f;
		return V * Env * 2.2f;
	}

	float Render(FVoiceEvent& E)
	{
		const float T = E.T;
		const float U = FMath::Clamp(T / E.Dur, 0.f, 1.f);
		const float P = Pitch * E.Var;
		if (E.Kind == EEv::Footstep)
		{
			const float Env = FMath::Exp(-T / 0.022f);
			float Y = 0.f;
			switch (E.Surface)
			{
			case ECatSurface::RugPlush:
			case ECatSurface::Fabric: Y = E.F1.LP(Rng.Bi()) * FMath::Exp(-T / 0.035f) * 0.35f; break;
			case ECatSurface::LawnGrass:
			{
				const float Crackle = Rng.Uni() > 0.985f ? Rng.Bi() * 3.f : 0.f;
				Y = E.F1.BP(Rng.Bi() + Crackle) * FMath::Exp(-T / 0.06f) * 0.9f;
				break;
			}
			case ECatSurface::Metal: Y = E.F1.HP(Rng.Bi()) * FMath::Exp(-T / 0.004f) * 0.4f + (E.M1.Tick(T < 0.002f ? 1.f : 0.f) + E.M2.Tick(T < 0.002f ? 1.f : 0.f) + E.M3.Tick(T < 0.002f ? 1.f : 0.f)) * 4.f; break;
			default:
				Y = E.F1.LP(Rng.Bi()) * Env * 0.7f + E.M1.Tick(T < 0.0015f ? Rng.Bi() : 0.f) * 6.f;
				break;
			}
			return Y * E.Amp * 0.5f;
		}
		switch (E.Voice)
		{
		case ECatVoice::Meow:
		{
			// m-e-o-w: rising then falling pitch, formants sweep e -> o -> w
			const float F0 = P * (0.85f + 0.42f * FMath::Sin(PI * FMath::Pow(U, 0.75f))) * (1.f - 0.18f * U) * (1.f + 0.015f * FMath::Sin(TwoPi * 6.f * T));
			const float Fm1 = U < 0.3f ? FMath::Lerp(500.f, 950.f, U / 0.3f) : (U < 0.7f ? FMath::Lerp(950.f, 780.f, (U - 0.3f) / 0.4f) : FMath::Lerp(780.f, 420.f, (U - 0.7f) / 0.3f));
			const float Fm2 = U < 0.3f ? FMath::Lerp(1500.f, 2300.f, U / 0.3f) : FMath::Lerp(2300.f, 1000.f, (U - 0.3f) / 0.7f);
			const float Env = SmoothStep(0.f, 0.09f, U) * (1.f - SmoothStep(0.62f, 1.f, U));
			return Vocal(E, F0, Fm1, Fm2, 3100.f, Env, 0.08f) * E.Amp;
		}
		case ECatVoice::Chirp:
		{
			const float F0 = P * FMath::Lerp(1.2f, 2.1f, SmoothStep(0.f, 1.f, U));
			const float Env = SmoothStep(0.f, 0.15f, U) * (1.f - SmoothStep(0.6f, 1.f, U));
			return Vocal(E, F0, 750.f, 2100.f, 3400.f, Env, 0.05f) * E.Amp;
		}
		case ECatVoice::TagYoureIt:
		{
			const float Ul = FMath::Fmod(T, 0.17f) / 0.17f;
			const float F0 = P * FMath::Lerp(1.3f, 2.2f, Ul);
			const float Env = SmoothStep(0.f, 0.15f, Ul) * (1.f - SmoothStep(0.55f, 1.f, Ul));
			return Vocal(E, F0, 800.f, 2200.f, 3500.f, Env, 0.05f) * E.Amp;
		}
		case ECatVoice::Trill:
		case ECatVoice::PurrStart:
		{
			const float Roll = 0.55f + 0.45f * FMath::Sin(TwoPi * 26.f * T);
			const float F0 = P * (E.Voice == ECatVoice::PurrStart ? 0.8f : 1.1f) * (1.f + 0.08f * U);
			const float Env = SmoothStep(0.f, 0.12f, U) * (1.f - SmoothStep(0.7f, 1.f, U)) * Roll;
			return Vocal(E, F0, 620.f, 1800.f, 3000.f, Env, 0.06f) * E.Amp * (E.Voice == ECatVoice::PurrStart ? 0.5f : 0.9f);
		}
		case ECatVoice::Hiss:
		{
			const float N = Rng.Bi();
			const float Spit = T < 0.03f ? 1.6f : 1.f;
			const float Env = SmoothStep(0.f, 0.05f, U) * (1.f - SmoothStep(0.6f, 1.f, U)) * Spit;
			return (E.F1.BP(N) * 0.9f + E.F2.HP(N) * 0.35f) * Env * E.Amp * 0.9f;
		}
		case ECatVoice::Yowl:
		{
			const float F0 = P * 0.62f * (1.f + 0.22f * FMath::Sin(TwoPi * 2.1f * T)) * (1.f + 0.02f * Rng.Bi());
			const float Growl = 0.65f + 0.35f * FMath::Sin(TwoPi * 31.f * T);
			const float Fm1 = 650.f + 170.f * FMath::Sin(PI * U);
			const float Fm2 = 1000.f + 350.f * FMath::Sin(PI * U);
			const float Env = SmoothStep(0.f, 0.1f, U) * (1.f - SmoothStep(0.72f, 1.f, U)) * Growl;
			return Vocal(E, F0, Fm1, Fm2, 2700.f, Env, 0.12f) * E.Amp * 1.1f;
		}
		case ECatVoice::DefeatYowl:
		{
			const float F0 = P * FMath::Lerp(0.95f, 0.45f, U) * (1.f + 0.03f * FMath::Sin(TwoPi * 7.f * T));
			const float Env = SmoothStep(0.f, 0.08f, U) * (1.f - SmoothStep(0.55f, 1.f, U));
			return Vocal(E, F0, FMath::Lerp(800.f, 450.f, U), FMath::Lerp(1300.f, 850.f, U), 2600.f, Env, 0.1f) * E.Amp;
		}
		case ECatVoice::Bap:
		{
			const float Click = E.F1.LP(Rng.Bi()) * FMath::Exp(-T / 0.006f);
			return (Click * 0.8f + E.M1.Tick(T < 0.0015f ? 1.f : 0.f) * 5.f) * E.Amp * 0.6f;
		}
		case ECatVoice::LandThump:
			return (E.F1.LP(Rng.Bi()) * FMath::Exp(-T / 0.02f) + E.M1.Tick(T < 0.002f ? 1.f : 0.f) * 6.f) * E.Amp * 0.45f;
		case ECatVoice::Whoosh:
		{
			if ((E.Counter++ & 31) == 0)
			{
				E.F1.Set(FMath::Lerp(350.f, 1500.f, U), 1.4f, Fs);
			}
			return E.F1.BP(Rng.Bi()) * FMath::Sin(PI * U) * E.Amp * 0.35f;
		}
		case ECatVoice::Sniff:
		{
			const float Ph = FMath::Fmod(T, 0.14f);
			const float Env = Ph < 0.07f ? FMath::Sin(PI * Ph / 0.07f) : 0.f;
			return E.F1.BP(Rng.Bi()) * Env * E.Amp * 0.6f;
		}
		default:
			return 0.f;
		}
	}

	float RenderPurr(float Dt)
	{
		PurrLevel += (PurrTarget - PurrLevel) * FMath::Min(1.f, Dt * 2.5f);
		if (PurrLevel < 0.002f)
		{
			return 0.f;
		}
		BreathPhase += Dt / 2.4f;
		BreathPhase -= FMath::FloorToFloat(BreathPhase);
		const bool bInhale = BreathPhase < 0.45f;
		const float Rate = (24.f + Depth * 5.f) * (bInhale ? 1.f : 0.92f);
		PulsePhase += Rate * Dt;
		PulsePhase -= FMath::FloorToFloat(PulsePhase);
		const float Pulse = FMath::Pow(FMath::Sin(PI * PulsePhase), 4.f);
		const float Body = PurrBody.BP(PurrLP.LP(Rng.Bi()) * 3.f) + 0.25f * FMath::Sin(TwoPi * PulsePhase * 2.f);
		const float BreathEnv = bInhale ? 0.65f : 1.f;
		const float Gap = SmoothStep(0.f, 0.05f, FMath::Abs(BreathPhase - 0.45f)) * SmoothStep(0.f, 0.05f, FMath::Min(BreathPhase, 1.f - BreathPhase));
		return Body * Pulse * BreathEnv * Gap * PurrLevel * (0.5f + 0.4f * Depth);
	}

	float Fs;
	float Pitch, Bright, Depth;
	FRng Rng;
	FVoiceEvent Events[12];
	float PurrTarget = 0.f;
	float PurrLevel = 0.f;
	float BreathPhase = 0.f;
	float PulsePhase = 0.f;
	FOnePole PurrLP;
	FSVF PurrBody;
};

UCatSynthComponent::UCatSynthComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 1;
	bAutoActivate = true;
	CatAudio::ApplyWorldAttenuation(this, 1500.f, 40.f);
}

void UCatSynthComponent::BeginPlay()
{
	Super::BeginPlay();
	Start();
}

ISoundGeneratorPtr UCatSynthComponent::CreateSoundGenerator(const FSoundGeneratorInitParams& InParams)
{
	TSharedPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> G = MakeShared<FCatVoiceGenerator, ESPMode::ThreadSafe>(
		InParams.SampleRate, Pitch, Bright, Depth, (uint32)(GetUniqueID() * 2654435761u) | 1u);
	G->SetPurr(PurrTarget);
	{
		FScopeLock L(&GenLock);
		Gen = G;
	}
	return G;
}

TSharedPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> UCatSynthComponent::GetGen() const
{
	FScopeLock L(&GenLock);
	return Gen.Pin();
}

void UCatSynthComponent::Configure(float PitchHz, float Brightness, float PurrDepth)
{
	Pitch = PitchHz;
	Bright = Brightness;
	Depth = PurrDepth;
	if (TSharedPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> G = GetGen())
	{
		TWeakPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, PitchHz, Brightness, PurrDepth]() { if (auto P = W.Pin()) { P->Configure(PitchHz, Brightness, PurrDepth); } });
	}
}

void UCatSynthComponent::TriggerVoice(ECatVoice V, float Intensity)
{
	NumVoiceEvents++;
	if (TSharedPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> G = GetGen())
	{
		TWeakPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, V, Intensity]() { if (auto P = W.Pin()) { P->Start(EEv::Voice, V, ECatSurface::Default, Intensity); } });
	}
}

void UCatSynthComponent::TriggerFootstep(ECatSurface S, float Intensity)
{
	NumFootsteps++;
	if (TSharedPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> G = GetGen())
	{
		TWeakPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, S, Intensity]() { if (auto P = W.Pin()) { P->Start(EEv::Footstep, ECatVoice::Meow, S, Intensity); } });
	}
}

void UCatSynthComponent::SetPurr(float Level)
{
	PurrTarget = FMath::Clamp(Level, 0.f, 1.f);
	if (TSharedPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> G = GetGen())
	{
		TWeakPtr<FCatVoiceGenerator, ESPMode::ThreadSafe> W = G;
		const float L = PurrTarget;
		G->Post([W, L]() { if (auto P = W.Pin()) { P->SetPurr(L); } });
	}
}
