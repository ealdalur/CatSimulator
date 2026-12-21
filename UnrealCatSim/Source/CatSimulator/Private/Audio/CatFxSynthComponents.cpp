#include "CatFxSynthComponents.h"
#include "CatSynthComponent.h"
#include "CatDSP.h"
#include "Sound/SoundGenerator.h"

using namespace CatDSP;

// =============================================================================================
// Impact + foley generator
// =============================================================================================
namespace
{
	struct FModeSpec { float F, Decay, Gain; };

	struct FImpactEvent
	{
		bool bActive = false;
		bool bFoley = false;
		ECatImpactMaterial Mat = ECatImpactMaterial::Default;
		ECatFoley Foley = ECatFoley::DoorLatch;
		float T = 0.f, Dur = 0.5f, Amp = 1.f, Var = 1.f;
		FMode Modes[6];
		int32 NumModes = 0;
		FSVF Noise1, Noise2;
		FSine S1, S2;
		FSaw Saw;
		float NoiseDecay = 0.01f, NoiseGain = 0.3f;
		int32 Counter = 0;
	};
}

class FCatImpactGenerator : public ISoundGenerator
{
public:
	explicit FCatImpactGenerator(float InFs, uint32 Seed) : Fs(InFs > 0.f ? InFs : 48000.f), Rng(Seed)
	{
		HumLP.Set(700.f, 0.7f, Fs);
		HumNoise.Set(3200.f, 0.8f, Fs);
	}
	void Post(TFunction<void()>&& C) { SynthCommand(MoveTemp(C)); }

	FImpactEvent& Alloc()
	{
		FImpactEvent* E = nullptr;
		float Oldest = -1.f;
		for (FImpactEvent& X : Events)
		{
			if (!X.bActive) { E = &X; break; }
			if (X.T > Oldest) { Oldest = X.T; E = &X; }
		}
		*E = FImpactEvent();
		E->bActive = true;
		E->Var = 0.94f + 0.12f * Rng.Uni();
		return *E;
	}

	void Impact(ECatImpactMaterial M, float Intensity, float Size)
	{
		FImpactEvent& E = Alloc();
		E.Mat = M;
		E.Amp = FMath::Clamp(Intensity, 0.05f, 1.5f);
		const float S = FMath::Clamp(FMath::Sqrt(15.f / FMath::Max(2.f, Size)), 0.45f, 2.2f) * E.Var;
		static const FModeSpec Glass[] = { {2100, .35f, 1}, {3400, .28f, .7f}, {5200, .2f, .5f}, {7900, .12f, .3f} };
		static const FModeSpec Ceramic[] = { {1400, .18f, 1}, {2600, .14f, .7f}, {3900, .1f, .5f}, {6100, .07f, .3f} };
		static const FModeSpec Plastic[] = { {600, .05f, 1}, {1250, .04f, .6f}, {2300, .03f, .4f} };
		static const FModeSpec Book[] = { {180, .05f, 1}, {420, .04f, .5f} };
		static const FModeSpec Metal[] = { {520, .9f, 1}, {1340, .7f, .7f}, {2470, .5f, .5f}, {3910, .35f, .35f}, {5100, .25f, .25f} };
		static const FModeSpec Wood[] = { {300, .08f, 1}, {750, .06f, .6f}, {1500, .04f, .35f} };
		const FModeSpec* Spec = Wood; int32 Num = 3;
		E.NoiseDecay = 0.004f; E.NoiseGain = 0.25f;
		float NoiseFc = 2500.f;
		switch (M)
		{
		case ECatImpactMaterial::Glass: Spec = Glass; Num = 4; E.NoiseDecay = 0.002f; NoiseFc = 6000.f; break;
		case ECatImpactMaterial::Ceramic: Spec = Ceramic; Num = 4; E.NoiseDecay = 0.003f; NoiseFc = 4500.f; break;
		case ECatImpactMaterial::Plastic: Spec = Plastic; Num = 3; E.NoiseDecay = 0.006f; NoiseFc = 2000.f; E.NoiseGain = 0.4f; break;
		case ECatImpactMaterial::Plush: Spec = nullptr; Num = 0; E.NoiseDecay = 0.05f; NoiseFc = 300.f; E.NoiseGain = 0.6f; break;
		case ECatImpactMaterial::Book: Spec = Book; Num = 2; E.NoiseDecay = 0.025f; NoiseFc = 1200.f; E.NoiseGain = 0.6f; break;
		case ECatImpactMaterial::Metal: Spec = Metal; Num = 5; E.NoiseDecay = 0.002f; NoiseFc = 5000.f; break;
		default: break;
		}
		E.NumModes = Num;
		float Longest = E.NoiseDecay * 6.f;
		for (int32 I = 0; I < Num; ++I)
		{
			E.Modes[I].Set(Spec[I].F * S, Spec[I].Decay, Spec[I].Gain, Fs);
			Longest = FMath::Max(Longest, Spec[I].Decay * 6.f);
		}
		E.Noise1.Set(NoiseFc, 0.7f, Fs);
		E.Dur = FMath::Min(Longest, 3.f);
	}

	void Foley(ECatFoley F, float Intensity, float Duration)
	{
		if (F == ECatFoley::MachineHum)
		{
			HumTarget = FMath::Clamp(Intensity, 0.f, 1.f);
			return;
		}
		FImpactEvent& E = Alloc();
		E.bFoley = true;
		E.Foley = F;
		E.Amp = FMath::Clamp(Intensity, 0.05f, 1.5f);
		switch (F)
		{
		case ECatFoley::DoorCreak: E.Dur = Duration > 0.f ? Duration : 0.5f; E.Noise1.Set(900.f, 6.f, Fs); E.Noise2.Set(1900.f, 5.f, Fs); break;
		case ECatFoley::DoorLatch:
			E.Dur = 0.2f; E.NumModes = 3;
			E.Modes[0].Set(2500.f * E.Var, 0.03f, 1.f, Fs); E.Modes[1].Set(4100.f * E.Var, 0.02f, .6f, Fs); E.Modes[2].Set(160.f, 0.04f, 1.f, Fs);
			E.Noise1.Set(3000.f, 0.8f, Fs); E.NoiseDecay = 0.003f; E.NoiseGain = 0.4f;
			break;
		case ECatFoley::DoorThud:
			E.Dur = 0.4f; E.NumModes = 2;
			E.Modes[0].Set(85.f * E.Var, 0.09f, 1.f, Fs); E.Modes[1].Set(210.f * E.Var, 0.05f, 0.5f, Fs);
			E.Noise1.Set(500.f, 0.7f, Fs); E.NoiseDecay = 0.02f; E.NoiseGain = 0.6f;
			break;
		case ECatFoley::SlideRumble: E.Dur = Duration > 0.f ? Duration : 0.8f; E.Noise1.Set(280.f, 0.9f, Fs); E.Noise2.Set(2400.f, 1.2f, Fs); break;
		case ECatFoley::GarageMotor: E.Dur = Duration > 0.f ? Duration : 6.f; E.Noise1.Set(500.f, 0.8f, Fs); E.Noise2.Set(3500.f, 2.f, Fs); break;
		case ECatFoley::Ding:
			E.Dur = 1.2f; E.NumModes = 3;
			E.Modes[0].Set(1318.5f, 0.6f, 1.f, Fs); E.Modes[1].Set(1975.5f, 0.45f, 0.6f, Fs); E.Modes[2].Set(2637.f, 0.3f, 0.3f, Fs);
			E.Noise1.Set(5000.f, 0.7f, Fs); E.NoiseDecay = 0.001f; E.NoiseGain = 0.1f;
			break;
		case ECatFoley::Splash: E.Dur = 0.9f; E.Noise1.Set(1800.f, 0.6f, Fs); E.Noise2.Set(600.f, 1.5f, Fs); break;
		case ECatFoley::Rattle: E.Dur = Duration > 0.f ? Duration : 0.4f; E.Noise1.Set(3800.f, 1.f, Fs); break;
		default: E.Dur = 0.3f; break;
		}
	}

	void SetHum(float L, float P) { HumTarget = FMath::Clamp(L, 0.f, 1.f); HumPitch = P; }

	virtual int32 GetDesiredNumSamplesToRenderPerCallback() const override { return 512; }

	virtual int32 OnGenerateAudio(float* Out, int32 N) override
	{
		const float Dt = 1.f / Fs;
		for (int32 I = 0; I < N; ++I)
		{
			float Y = 0.f;
			for (FImpactEvent& E : Events)
			{
				if (!E.bActive) continue;
				Y += E.bFoley ? RenderFoley(E) : RenderImpact(E);
				E.T += Dt;
				if (E.T >= E.Dur) E.bActive = false;
			}
			Y += RenderHum(Dt);
			Out[I] = SoftClip(Y * 0.7f);
		}
		return N;
	}

private:
	float RenderImpact(FImpactEvent& E)
	{
		const float Exc = E.T < 0.0012f ? Rng.Bi() : 0.f;
		float Y = 0.f;
		for (int32 I = 0; I < E.NumModes; ++I)
		{
			Y += E.Modes[I].Tick(Exc);
		}
		Y *= 6.f;
		Y += E.Noise1.LP(Rng.Bi()) * FMath::Exp(-E.T / E.NoiseDecay) * E.NoiseGain;
		return Y * E.Amp;
	}

	float RenderFoley(FImpactEvent& E)
	{
		const float T = E.T;
		const float U = FMath::Clamp(T / E.Dur, 0.f, 1.f);
		switch (E.Foley)
		{
		case ECatFoley::DoorCreak:
		{
			// stick-slip friction squeal: pulse train through two resonant bands, wandering rate
			const float Rate = 90.f + 140.f * FMath::Sin(PI * U) + 25.f * FMath::Sin(TwoPi * 3.3f * T);
			E.S1.Phase += Rate / Fs;
			float Imp = 0.f;
			if (E.S1.Phase >= 1.f) { E.S1.Phase -= 1.f; Imp = 1.f + 0.5f * Rng.Bi(); }
			const float Env = SmoothStep(0.f, 0.1f, U) * (1.f - SmoothStep(0.7f, 1.f, U));
			return (E.Noise1.BP(Imp) * 1.6f + E.Noise2.BP(Imp) * 1.1f) * Env * E.Amp * 0.5f;
		}
		case ECatFoley::SlideRumble:
		{
			const float Env = SmoothStep(0.f, 0.08f, U) * (1.f - SmoothStep(0.8f, 1.f, U));
			const float N = Rng.Bi();
			const float Grit = (Rng.Uni() > 0.995f) ? Rng.Bi() * 2.f : 0.f;
			return (E.Noise1.LP(N) * 1.2f * (0.8f + 0.2f * FMath::Sin(TwoPi * 11.f * T)) + E.Noise2.BP(Grit) * 0.6f) * Env * E.Amp * 0.6f;
		}
		case ECatFoley::GarageMotor:
		{
			const float Env = SmoothStep(0.f, 0.05f, U) * (1.f - SmoothStep(0.92f, 1.f, U));
			const float Hum = E.Saw.Next(60.f, Fs) * 0.4f + E.S2.Next(120.f, Fs) * 0.3f;
			const float Chain = ((int32)(T * 22.f) % 2 == 0 && Rng.Uni() > 0.9f) ? Rng.Bi() * 2.f : 0.f;
			return (E.Noise1.LP(Hum) * 1.4f + E.Noise2.BP(Chain) * 0.5f) * Env * E.Amp * 0.55f;
		}
		case ECatFoley::Splash:
		{
			const float N = Rng.Bi();
			const float Bubbles = (Rng.Uni() > 0.997f) ? 1.f : 0.f;
			if (Bubbles > 0.f) E.Modes[0].Set(400.f + 900.f * Rng.Uni(), 0.02f, 1.f, Fs);
			return (E.Noise1.BP(N) * FMath::Exp(-T / 0.12f) * 1.2f + E.Noise2.BP(N) * FMath::Exp(-T / 0.3f) * 0.5f + E.Modes[0].Tick(Bubbles) * 3.f) * E.Amp * 0.6f;
		}
		case ECatFoley::Rattle:
		{
			const float Hit = Rng.Uni() > 0.993f ? Rng.Bi() * 2.f : 0.f;
			return E.Noise1.BP(Hit) * (1.f - U) * E.Amp;
		}
		default:
			return RenderImpact(E);
		}
	}

	float RenderHum(float Dt)
	{
		HumLevel += (HumTarget - HumLevel) * FMath::Min(1.f, Dt * 3.f);
		if (HumLevel < 0.002f) return 0.f;
		const float Motor = HumSaw.Next(118.f * HumPitch, Fs) * 0.3f + HumSine.Next(236.f * HumPitch, Fs) * 0.2f;
		const float Brush = HumNoise.BP(Rng.Bi()) * (0.6f + 0.4f * FMath::Sin(TwoPi * 7.f * HumSine.Phase));
		return (HumLP.LP(Motor) + Brush * 0.15f) * HumLevel * 0.5f;
	}

	float Fs;
	FRng Rng;
	FImpactEvent Events[10];
	float HumTarget = 0.f, HumLevel = 0.f, HumPitch = 1.f;
	FSaw HumSaw;
	FSine HumSine;
	FSVF HumLP, HumNoise;
};

// =============================================================================================
// Music generator: 16-step sequencer with four grooves
// =============================================================================================
class FCatMusicGenerator : public ISoundGenerator
{
public:
	explicit FCatMusicGenerator(float InFs) : Fs(InFs > 0.f ? InFs : 48000.f), Rng(0xC47u)
	{
		BassLP.Set(600.f, 1.2f, Fs);
		ChordLP.Set(1800.f, 0.9f, Fs);
		HatHP.Set(7500.f, 0.8f, Fs);
		SnareBP.Set(1800.f, 0.9f, Fs);
	}
	void Post(TFunction<void()>&& C) { SynthCommand(MoveTemp(C)); }

	void SetGroove(ECatGroove G, float V)
	{
		if (G != Groove)
		{
			Groove = G;
			Step = -1;
			StepTime = 1e9f;
			Bar = 0;
		}
		TargetVolume = G == ECatGroove::None ? 0.f : V;
	}

	virtual int32 GetDesiredNumSamplesToRenderPerCallback() const override { return 1024; }

	virtual int32 OnGenerateAudio(float* Out, int32 N) override
	{
		const float Dt = 1.f / Fs;
		const float Bpm = Groove == ECatGroove::Chiptune ? 140.f : Groove == ECatGroove::Breakbeat ? 128.f : Groove == ECatGroove::Studio ? 96.f : 108.f;
		const float StepDur = 60.f / Bpm / 4.f;
		for (int32 I = 0; I < N; ++I)
		{
			Volume += (TargetVolume - Volume) * FMath::Min(1.f, Dt * 2.f);
			if (Volume < 0.001f && TargetVolume == 0.f)
			{
				Out[I] = 0.f;
				continue;
			}
			StepTime += Dt;
			if (StepTime >= StepDur)
			{
				StepTime = 0.f;
				Step = (Step + 1) % 16;
				if (Step == 0) Bar = (Bar + 1) % 4;
				OnStep();
			}
			Out[I] = SoftClip(RenderSample(Dt) * Volume);
		}
		return N;
	}

private:
	// --- voices ---
	float KickT = 10.f, SnareT = 10.f, HatT = 10.f, BassT = 10.f, ChordT = 10.f, LeadT = 10.f;
	float KickPhase = 0.f, BassNote = 40.f, LeadNote = 76.f;
	float ChordNotes[3] = { 52, 55, 59 };
	FSaw BassOsc, ChordOsc[3];
	FPulse LeadOsc, ChipBass;
	FSine SnareTone;
	FSVF BassLP, ChordLP, HatHP, SnareBP;
	FPluck Strings[4];
	int32 NextString = 0;

	void Chord(int32 Root, bool bMinor, bool b7)
	{
		ChordNotes[0] = (float)Root;
		ChordNotes[1] = (float)(Root + (bMinor ? 3 : 4));
		ChordNotes[2] = (float)(Root + (b7 ? 10 : 7));
	}

	void OnStep()
	{
		const int32 S = Step;
		switch (Groove)
		{
		case ECatGroove::SelectionFunk:
		{
			static const int32 Kick[16] = { 1,0,0,0, 0,0,1,0, 0,0,1,0, 0,0,0,0 };
			static const int32 Snr[16] = { 0,0,0,0, 1,0,0,0, 0,0,0,0, 1,0,0,1 };
			static const int32 BassLine[16] = { 40,0,52,0, 0,40,0,43, 45,0,0,47, 0,45,43,0 };
			if (Kick[S]) KickT = 0.f;
			if (Snr[S]) SnareT = 0.f;
			if (S % 2 == 1) HatT = 0.f;
			if (BassLine[S]) { BassNote = (float)BassLine[S] + (Bar == 2 ? 5.f : 0.f); BassT = 0.f; }
			if (S == 2 || S == 7 || S == 10) { Chord(Bar == 2 ? 57 : 52, Bar != 2, true); ChordT = 0.f; }
			break;
		}
		case ECatGroove::Studio:
		{
			// G - D - Em - C, strummed acoustic
			static const int32 Roots[4] = { 55, 50, 52, 48 };
			static const bool Minor[4] = { false, false, true, false };
			if (S == 0 || S == 6 || S == 8 || S == 12 || S == 14)
			{
				Chord(Roots[Bar], Minor[Bar], false);
				const float Amp = (S == 0 || S == 8) ? 0.9f : 0.55f;
				for (int32 K = 0; K < 3; ++K)
				{
					Strings[NextString].Pluck(MidiToHz(ChordNotes[K] - 12.f + (K == 0 ? 0.f : 12.f)), Fs, 0.6f, Amp, Rng);
					NextString = (NextString + 1) % 4;
				}
				Strings[NextString].Pluck(MidiToHz((float)Roots[Bar] - 24.f), Fs, 0.4f, Amp, Rng);
				NextString = (NextString + 1) % 4;
			}
			if (S == 0 || S == 8) KickT = 0.f;
			if (S == 4 || S == 12) SnareT = 0.f;
			if (S % 4 == 2) HatT = 0.f;
			break;
		}
		case ECatGroove::Chiptune:
		{
			static const int32 Lead[16] = { 76,79,83,79, 76,79,83,86, 84,81,79,76, 74,76,79,0 };
			static const int32 Arp[4] = { 0, 4, 7, 12 };
			const int32 Roots[4] = { 45, 41, 43, 40 };
			if (Lead[S]) { LeadNote = (float)Lead[S] + (Bar % 2 ? -2.f : 0.f); LeadT = 0.f; }
			BassNote = (float)(Roots[Bar] + Arp[S % 4]);
			BassT = 0.f;
			if (S % 4 == 0) KickT = 0.f;
			if (S % 8 == 4) SnareT = 0.f;
			HatT = 0.f;
			break;
		}
		case ECatGroove::Breakbeat:
		{
			static const int32 Kick[16] = { 1,0,0,0, 0,0,0,0, 0,0,1,1, 0,0,0,0 };
			static const int32 Snr[16] = { 0,0,0,0, 1,0,0,1, 0,1,0,0, 1,0,0,0 };
			if (Kick[S]) KickT = 0.f;
			if (Snr[S]) SnareT = 0.f;
			if (S % 2 == 0) HatT = 0.f;
			if (S == 0 || S == 10) { BassNote = (float)(Bar == 3 ? 38 : 36); BassT = 0.f; }
			if (S == 0) { Chord(Bar % 2 ? 53 : 48, Bar % 2 == 0, true); ChordT = 0.f; }
			break;
		}
		default: break;
		}
	}

	float RenderSample(float Dt)
	{
		float Y = 0.f;
		// kick: pitch-dropping sine
		if (KickT < 0.4f)
		{
			const float F = 45.f + 90.f * FMath::Exp(-KickT / 0.03f);
			KickPhase += F / Fs; KickPhase -= FMath::FloorToFloat(KickPhase);
			Y += FMath::Sin(TwoPi * KickPhase) * FMath::Exp(-KickT / 0.16f) * 0.9f;
			KickT += Dt;
		}
		if (SnareT < 0.3f)
		{
			Y += (SnareBP.BP(Rng.Bi()) * 1.2f + SnareTone.Next(190.f, Fs) * 0.35f) * FMath::Exp(-SnareT / 0.08f) * 0.6f;
			SnareT += Dt;
		}
		if (HatT < 0.08f)
		{
			Y += HatHP.HP(Rng.Bi()) * FMath::Exp(-HatT / 0.018f) * 0.22f;
			HatT += Dt;
		}
		switch (Groove)
		{
		case ECatGroove::Chiptune:
		{
			if (LeadT < 0.3f) { Y += LeadOsc.Next(MidiToHz(LeadNote), 0.25f, Fs) * FMath::Exp(-LeadT / 0.2f) * 0.18f; LeadT += Dt; }
			// triangle-ish bass via low-passed 50% pulse
			Y += BassLP.LP(ChipBass.Next(MidiToHz(BassNote), 0.5f, Fs)) * FMath::Exp(-BassT / 0.12f) * 0.3f;
			BassT += Dt;
			break;
		}
		case ECatGroove::Studio:
		{
			for (FPluck& P : Strings) { Y += P.Tick() * 0.45f; }
			break;
		}
		default:
		{
			if (BassT < 0.5f)
			{
				Y += BassLP.LP(BassOsc.Next(MidiToHz(BassNote), Fs)) * FMath::Exp(-BassT / 0.22f) * 0.45f;
				BassT += Dt;
			}
			if (ChordT < 0.9f)
			{
				float C = 0.f;
				for (int32 K = 0; K < 3; ++K) { C += ChordOsc[K].Next(MidiToHz(ChordNotes[K]) * (1.f + 0.002f * K), Fs); }
				const float Env = Groove == ECatGroove::Breakbeat ? SmoothStep(0.f, 0.2f, ChordT) * FMath::Exp(-ChordT / 0.8f) : FMath::Exp(-ChordT / 0.09f);
				Y += ChordLP.LP(C) * Env * 0.12f;
				ChordT += Dt;
			}
			break;
		}
		}
		return Y;
	}

	float Fs;
	FRng Rng;
	ECatGroove Groove = ECatGroove::None;
	int32 Step = -1, Bar = 0;
	float StepTime = 1e9f;
	float Volume = 0.f, TargetVolume = 0.f;
};

// =============================================================================================
// Components
// =============================================================================================
UCatImpactSynthComponent::UCatImpactSynthComponent(const FObjectInitializer& OI) : Super(OI)
{
	NumChannels = 1;
	bAutoActivate = true;
	CatAudio::ApplyWorldAttenuation(this, 2200.f, 60.f);
}

void UCatImpactSynthComponent::BeginPlay()
{
	Super::BeginPlay();
	Start();
}

ISoundGeneratorPtr UCatImpactSynthComponent::CreateSoundGenerator(const FSoundGeneratorInitParams& P)
{
	TSharedPtr<FCatImpactGenerator, ESPMode::ThreadSafe> G = MakeShared<FCatImpactGenerator, ESPMode::ThreadSafe>(P.SampleRate, (uint32)GetUniqueID() * 747796405u | 1u);
	FScopeLock L(&GenLock);
	Gen = G;
	return G;
}

TSharedPtr<FCatImpactGenerator, ESPMode::ThreadSafe> UCatImpactSynthComponent::GetGen() const
{
	FScopeLock L(&GenLock);
	return Gen.Pin();
}

void UCatImpactSynthComponent::TriggerImpact(ECatImpactMaterial M, float Intensity, float Size)
{
	NumTriggers++;
	if (auto G = GetGen())
	{
		TWeakPtr<FCatImpactGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, M, Intensity, Size]() { if (auto P = W.Pin()) P->Impact(M, Intensity, Size); });
	}
}

void UCatImpactSynthComponent::TriggerFoley(ECatFoley F, float Intensity, float Duration)
{
	NumTriggers++;
	if (auto G = GetGen())
	{
		TWeakPtr<FCatImpactGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, F, Intensity, Duration]() { if (auto P = W.Pin()) P->Foley(F, Intensity, Duration); });
	}
}

void UCatImpactSynthComponent::SetHum(float Level, float PitchScale)
{
	if (auto G = GetGen())
	{
		TWeakPtr<FCatImpactGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, Level, PitchScale]() { if (auto P = W.Pin()) P->SetHum(Level, PitchScale); });
	}
}

UCatMusicSynthComponent::UCatMusicSynthComponent(const FObjectInitializer& OI) : Super(OI)
{
	NumChannels = 1;
	bAutoActivate = true;
	CatAudio::ApplyWorldAttenuation(this, 2400.f, 150.f);
}

void UCatMusicSynthComponent::MakeNonSpatial()
{
	bAllowSpatialization = false;
	bOverrideAttenuation = true;
	AttenuationOverrides.bAttenuate = false;
	AttenuationOverrides.bSpatialize = false;
	AttenuationOverrides.bEnableOcclusion = false;
	AttenuationOverrides.bEnableReverbSend = false;
	bIsUISound = true;
}

void UCatMusicSynthComponent::BeginPlay()
{
	Super::BeginPlay();
	Start();
}

ISoundGeneratorPtr UCatMusicSynthComponent::CreateSoundGenerator(const FSoundGeneratorInitParams& P)
{
	TSharedPtr<FCatMusicGenerator, ESPMode::ThreadSafe> G = MakeShared<FCatMusicGenerator, ESPMode::ThreadSafe>(P.SampleRate);
	G->SetGroove(Groove, Volume);
	FScopeLock L(&GenLock);
	Gen = G;
	return G;
}

TSharedPtr<FCatMusicGenerator, ESPMode::ThreadSafe> UCatMusicSynthComponent::GetGen() const
{
	FScopeLock L(&GenLock);
	return Gen.Pin();
}

void UCatMusicSynthComponent::SetGroove(ECatGroove InGroove, float InVolume)
{
	Groove = InGroove;
	Volume = InVolume;
	if (auto G = GetGen())
	{
		TWeakPtr<FCatMusicGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, InGroove, InVolume]() { if (auto P = W.Pin()) P->SetGroove(InGroove, InVolume); });
	}
}

ACatAudioEmitter::ACatAudioEmitter()
{
	PrimaryActorTick.bCanEverTick = false;
	Synth = CreateDefaultSubobject<UCatImpactSynthComponent>(TEXT("Synth"));
	RootComponent = Synth;
}
