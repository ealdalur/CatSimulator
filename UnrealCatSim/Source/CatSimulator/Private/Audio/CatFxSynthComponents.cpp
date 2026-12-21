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
// Calm: generative ambient piece for the attract / demo mode (stereo).
// Felt piano (additive partials with inharmonic stretch and two-stage decay), a warm low-passed pad that crossfades
// between chords, and a Freeverb-style stereo reverb. Slow 8-chord cycle in C major / F lydian colours; the left hand
// plays the bass and an occasional broken chord, the right hand sparse arpeggio notes and, now and then, a short
// pentatonic phrase that lands on a chord tone - lots of space between notes. Seeded randomness: it never repeats.
// =============================================================================================
namespace CatCalm
{
	struct FOsc // rotating phasor: one sine per sample for a multiply-add
	{
		float Re = 1.f, Im = 0.f, C = 1.f, S = 0.f;
		void Set(float Freq, float Fs, float Phase)
		{
			const float W = TwoPi * Freq / Fs;
			C = FMath::Cos(W); S = FMath::Sin(W);
			Re = FMath::Cos(Phase); Im = FMath::Sin(Phase);
		}
		FORCEINLINE float Next()
		{
			const float R = Re * C - Im * S;
			Im = Re * S + Im * C;
			Re = R;
			return Im;
		}
		FORCEINLINE void Renorm() { const float G = 1.5f - 0.5f * (Re * Re + Im * Im); Re *= G; Im *= G; }
	};

	struct FPianoVoice
	{
		static constexpr int32 NP = 7;
		FOsc P[NP];
		float AmpFast[NP], AmpSlow[NP], MulFast[NP], MulSlow[NP];
		int32 NumP = 0;
		float Attack = 0.f, AttackInc = 0.f;
		float Thump = 0.f, ThumpMul = 0.f;
		float PanL = 0.7f, PanR = 0.7f;
		bool bActive = false;
		int32 Counter = 0;
		float Level() const { float L = 0.f; for (int32 K = 0; K < NumP; ++K) L += AmpFast[K] + AmpSlow[K]; return L; }

		void Start(float Midi, float Vel, float Fs, FRng& R)
		{
			const float F0 = MidiToHz(Midi);
			const float B = 0.00032f; // string stiffness: partials run slightly sharp
			// long low notes, shorter highs (seconds to -60 dB for the fundamental)
			const float T60 = FMath::Clamp(10.f * FMath::Sqrt(220.f / F0), 2.2f, 13.f);
			NumP = 0;
			for (int32 K = 1; K <= NP; ++K)
			{
				const float Fk = F0 * K * FMath::Sqrt(1.f + B * K * K);
				if (Fk > 0.42f * Fs) break;
				// soft felt hammer: steep spectral roll-off, a little brighter when played harder
				const float A = FMath::Pow((float)K, -(2.1f - 0.9f * Vel)) * (K == 2 ? 0.8f : 1.f);
				const float Tk = T60 / (1.f + 0.75f * (K - 1));
				const int32 I = NumP++;
				P[I].Set(Fk * (1.f + 0.0006f * R.Bi()), Fs, R.Uni() * TwoPi);
				AmpFast[I] = A * Vel * 0.55f; // the prompt sound that dies quickly ...
				AmpSlow[I] = A * Vel * 0.45f; // ... and the singing after-sound
				MulFast[I] = FMath::Exp(-6.9f / (FMath::Min(Tk, 1.1f) * 0.35f * Fs));
				MulSlow[I] = FMath::Exp(-6.9f / (Tk * Fs));
			}
			Attack = 0.f;
			AttackInc = 1.f / (0.006f * Fs);
			Thump = 0.05f * Vel;
			ThumpMul = FMath::Exp(-1.f / (0.012f * Fs));
			const float Pan = FMath::Clamp((Midi - 62.f) / 44.f, -0.45f, 0.45f); // low notes left, highs right
			PanL = FMath::Cos((Pan + 1.f) * 0.25f * PI);
			PanR = FMath::Sin((Pan + 1.f) * 0.25f * PI);
			bActive = NumP > 0;
			Counter = 0;
		}

		FORCEINLINE float Tick(FRng& R, FOnePole& ThumpLP)
		{
			float Y = 0.f;
			for (int32 K = 0; K < NumP; ++K)
			{
				Y += P[K].Next() * (AmpFast[K] + AmpSlow[K]);
				AmpFast[K] *= MulFast[K];
				AmpSlow[K] *= MulSlow[K];
			}
			if (Attack < 1.f) { Attack = FMath::Min(1.f, Attack + AttackInc); Y *= Attack; }
			if (Thump > 1e-5f) { Y += ThumpLP.LP(R.Bi()) * Thump; Thump *= ThumpMul; }
			if (++Counter >= 256)
			{
				Counter = 0;
				for (int32 K = 0; K < NumP; ++K) P[K].Renorm();
				if (Level() < 2e-5f) bActive = false;
			}
			return Y;
		}
	};

	struct FPadVoice
	{
		FSaw A, B;
		float Freq = 220.f, Env = 0.f, Target = 0.f, Rate = 0.f, Detune = 1.f;
		bool bActive = false;
	};

	template<int32 N> struct FDelay
	{
		float Buf[N];
		int32 Len = N, Idx = 0;
		FDelay() { FMemory::Memzero(Buf, sizeof(Buf)); }
		void SetLen(int32 L) { Len = FMath::Clamp(L, 1, N); Idx = 0; }
	};

	struct FComb : FDelay<2048>
	{
		float Store = 0.f;
		FORCEINLINE float Tick(float X, float Feedback, float Damp)
		{
			const float Out = Buf[Idx];
			Store = Out * (1.f - Damp) + Store * Damp;
			Buf[Idx] = X + Store * Feedback;
			if (++Idx >= Len) Idx = 0;
			return Out;
		}
	};

	struct FAllpass : FDelay<1024>
	{
		FORCEINLINE float Tick(float X)
		{
			const float B = Buf[Idx];
			Buf[Idx] = X + B * 0.5f;
			if (++Idx >= Len) Idx = 0;
			return B - X;
		}
	};

	/** Freeverb (Jezar's public-domain design): 8 parallel damped combs + 4 series allpasses per side. */
	struct FReverb
	{
		FComb CL[8], CR[8];
		FAllpass AL[4], AR[4];
		float Feedback = 0.9f, Damp = 0.25f;
		void Init(float Fs)
		{
			static const int32 Comb[8] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
			static const int32 Ap[4] = { 556, 441, 341, 225 };
			const float S = Fs / 44100.f;
			for (int32 I = 0; I < 8; ++I) { CL[I].SetLen((int32)(Comb[I] * S)); CR[I].SetLen((int32)((Comb[I] + 23) * S)); }
			for (int32 I = 0; I < 4; ++I) { AL[I].SetLen((int32)(Ap[I] * S)); AR[I].SetLen((int32)((Ap[I] + 23) * S)); }
		}
		FORCEINLINE void Tick(float In, float& OutL, float& OutR)
		{
			const float X = In * 0.015f;
			float L = 0.f, R = 0.f;
			for (int32 I = 0; I < 8; ++I) { L += CL[I].Tick(X, Feedback, Damp); R += CR[I].Tick(X, Feedback, Damp); }
			for (int32 I = 0; I < 4; ++I) { L = AL[I].Tick(L); R = AR[I].Tick(R); }
			OutL = L; OutR = R;
		}
	};

	struct FChordDef { int32 Bass; int32 Notes[4]; };
	// Fmaj9, Cmaj7/E, Dm9, Am7(11), Fmaj7, Em7, Dm7, Gsus2
	static const FChordDef Progression[8] = {
		{ 41, { 57, 60, 64, 67 } }, { 40, { 55, 59, 60, 64 } }, { 38, { 53, 57, 60, 64 } }, { 45, { 55, 60, 62, 64 } },
		{ 41, { 57, 60, 64, 69 } }, { 40, { 55, 59, 62, 67 } }, { 38, { 53, 57, 60, 65 } }, { 43, { 55, 57, 62, 67 } },
	};
	static const int32 Pentatonic[] = { 67, 69, 72, 74, 76, 79, 81, 84, 86 }; // G4 .. D6 (C major pentatonic)

	class FEngine
	{
	public:
		explicit FEngine(float InFs) : Fs(InFs), Rng(0x5EEDu ^ (uint32)FPlatformTime::Cycles())
		{
			Reverb.Init(Fs);
			PadLP.Set(720.f, 0.6f, Fs);
			PianoLPL.Set(3800.f, 0.6f, Fs);
			PianoLPR.Set(3800.f, 0.6f, Fs);
			ThumpLP.Set(900.f, Fs);
			StepDur = 60.f / 66.f / 2.f; // eighth notes at 66 BPM
		}

		void Reset() { Step = -1; StepTime = 1e9f; ChordIdx = -1; }

		FORCEINLINE void Render(float& OutL, float& OutR)
		{
			const float Dt = 1.f / Fs;
			StepTime += Dt;
			if (StepTime >= StepDur)
			{
				StepTime -= StepDur;
				if (StepTime > StepDur) StepTime = 0.f;
				Step = (Step + 1) % 16;
				OnStep();
			}
			// scheduled (humanised) notes
			for (int32 I = 0; I < NumPending; )
			{
				if (--Pending[I].Delay <= 0)
				{
					NoteOn(Pending[I].Midi, Pending[I].Vel);
					Pending[I] = Pending[--NumPending];
				}
				else
				{
					++I;
				}
			}
			float PL = 0.f, PR = 0.f;
			for (FPianoVoice& V : Voices)
			{
				if (!V.bActive) continue;
				const float Y = V.Tick(Rng, ThumpLP);
				PL += Y * V.PanL; PR += Y * V.PanR;
			}
			// tame the felt piano's top end and narrow the image a little (pitch panning only, no hard sides)
			PL = PianoLPL.LP(PL); PR = PianoLPR.LP(PR);
			const float Mid = 0.5f * (PL + PR), Side = 0.5f * (PL - PR) * 0.8f;
			PL = Mid + Side; PR = Mid - Side;
			float Pad = 0.f;
			for (FPadVoice& P : Pads)
			{
				if (!P.bActive) continue;
				P.Env += (P.Target - P.Env) * P.Rate;
				if (P.Target <= 0.f && P.Env < 1e-4f) { P.bActive = false; continue; }
				Pad += (P.A.Next(P.Freq, Fs) + P.B.Next(P.Freq * P.Detune, Fs)) * P.Env;
			}
			LfoPhase += 0.07f * Dt; if (LfoPhase > 1.f) LfoPhase -= 1.f;
			if (++PadCounter >= 64) { PadCounter = 0; PadLP.Set(640.f + 160.f * FMath::Sin(TwoPi * LfoPhase), 0.6f, Fs); }
			Pad = PadLP.LP(Pad) * 0.022f;
			float WL, WR;
			Reverb.Tick(0.5f * (PL + PR) + Pad * 1.6f, WL, WR);
			OutL = (PL * 0.62f + Pad + WL * 0.9f) * 2.8f;
			OutR = (PR * 0.62f + Pad + WR * 0.9f) * 2.8f;
		}

	private:
		struct FPending { float Midi; float Vel; int32 Delay; };

		void Schedule(float Midi, float Vel, float DelaySeconds = 0.f)
		{
			if (NumPending >= 24) return;
			// humanise: a few ms of looseness and +-8% velocity
			const float Jit = DelaySeconds + Rng.Uni() * 0.018f;
			Pending[NumPending++] = { Midi, FMath::Clamp(Vel * (1.f + 0.08f * Rng.Bi()), 0.05f, 1.f), FMath::Max(1, (int32)(Jit * Fs)) };
		}

		void NoteOn(float Midi, float Vel)
		{
			FPianoVoice* Best = nullptr;
			float BestLevel = 1e9f;
			for (FPianoVoice& V : Voices)
			{
				if (!V.bActive) { Best = &V; break; }
				const float L = V.Level();
				if (L < BestLevel) { BestLevel = L; Best = &V; }
			}
			Best->Start(Midi, Vel, Fs, Rng);
		}

		void SetPad(const FChordDef& Ch)
		{
			for (FPadVoice& P : Pads) { if (P.bActive) { P.Target = 0.f; P.Rate = 1.f / (2.8f * Fs); } }
			int32 Added = 0;
			for (FPadVoice& P : Pads)
			{
				if (P.bActive || Added >= 4) continue;
				const int32 Note = Added == 0 ? Ch.Bass + 12 : Ch.Notes[Added]; // root an octave up + three chord tones
				P.Freq = MidiToHz((float)Note);
				P.Detune = 1.f + (0.0035f + 0.002f * Rng.Uni()) * (Added % 2 ? 1.f : -1.f);
				P.Env = 0.f; P.Target = Added == 0 ? 0.8f : 0.6f; P.Rate = 1.f / (2.2f * Fs);
				P.bActive = true;
				++Added;
			}
		}

		void OnStep()
		{
			if (Step == 0)
			{
				ChordIdx = (ChordIdx + 1) % 8;
				const FChordDef& Ch = Progression[ChordIdx];
				SetPad(Ch);
				bBreath = Rng.Uni() < 0.14f;             // now and then only bass and pad: room to breathe
				LhPattern = (int32)(Rng.Uni() * 3.f);
				PhraseStart = Rng.Uni() < 0.55f ? 4 + 2 * (int32)(Rng.Uni() * 3.f) : -1;
				PhraseLeft = 0;
				Schedule((float)Ch.Bass, 0.42f);
				if (Rng.Uni() < 0.5f) Schedule((float)Ch.Bass + 12.f, 0.22f, 0.02f); // soft octave
			}
			const FChordDef& Ch = Progression[FMath::Max(0, ChordIdx)];
			// left hand: a slow broken chord in the middle register
			if (!bBreath)
			{
				if (LhPattern == 0 && (Step == 4 || Step == 8)) Schedule((float)Ch.Notes[Step == 4 ? 0 : 2], 0.26f);
				if (LhPattern == 1 && Step == 6) { Schedule((float)Ch.Notes[0], 0.24f); Schedule((float)Ch.Notes[1], 0.2f, 0.09f); }
				if (LhPattern == 2 && Step == 10) Schedule((float)Ch.Notes[1], 0.22f);
			}
			// right hand: sparse chord-tone sparkles an octave up
			if (!bBreath && PhraseLeft == 0 && Step % 2 == 1 && Rng.Uni() < 0.22f)
			{
				const int32 N = Ch.Notes[(int32)(Rng.Uni() * 4.f) % 4] + 12;
				if (N != LastHigh) { Schedule((float)N, 0.2f + 0.12f * Rng.Uni()); LastHigh = N; }
			}
			// melody: a 3-6 note pentatonic phrase walking by steps, landing on a chord tone
			if (!bBreath && Step == PhraseStart)
			{
				PhraseLeft = 3 + (int32)(Rng.Uni() * 4.f);
				Deg = 2 + (int32)(Rng.Uni() * 5.f);
				NextPhraseStep = Step;
			}
			if (PhraseLeft > 0 && Step == NextPhraseStep)
			{
				int32 Note = Pentatonic[Deg];
				if (PhraseLeft == 1)
				{
					// resolve to the nearest chord tone (an octave up)
					int32 Best = Note, BestD = 99;
					for (int32 K = 0; K < 4; ++K) { const int32 T = Ch.Notes[K] + 12; const int32 D = FMath::Abs(T - Note); if (D < BestD) { BestD = D; Best = T; } }
					Note = Best;
				}
				Schedule((float)Note, 0.3f + 0.16f * Rng.Uni());
				LastHigh = Note;
				--PhraseLeft;
				const int32 Move = (Rng.Uni() < 0.5f ? -1 : 1) * (Rng.Uni() < 0.75f ? 1 : 2);
				Deg = FMath::Clamp(Deg + Move, 0, (int32)UE_ARRAY_COUNT(Pentatonic) - 1);
				NextPhraseStep = FMath::Min(15, Step + 1 + (int32)(Rng.Uni() * 3.f)); // 1-3 eighths apart
				if (NextPhraseStep == Step) PhraseLeft = 0;
			}
		}

		float Fs;
		FRng Rng;
		FPianoVoice Voices[18];
		FPadVoice Pads[8];
		FPending Pending[24];
		int32 NumPending = 0;
		FReverb Reverb;
		FSVF PadLP, PianoLPL, PianoLPR;
		FOnePole ThumpLP;
		float StepDur = 0.45f, StepTime = 1e9f, LfoPhase = 0.f;
		int32 Step = -1, ChordIdx = -1, LhPattern = 0, PhraseStart = -1, PhraseLeft = 0, NextPhraseStep = 0, Deg = 4, LastHigh = 0, PadCounter = 0;
		bool bBreath = false;
	};
}

// =============================================================================================
// Music generator: 16-step sequencer with four grooves
// =============================================================================================
class FCatMusicGenerator : public ISoundGenerator
{
public:
	FCatMusicGenerator(float InFs, int32 InChannels)
		: Fs(InFs > 0.f ? InFs : 48000.f), Channels(FMath::Clamp(InChannels, 1, 2)), Rng(0xC47u)
	{
		BassLP.Set(600.f, 1.2f, Fs);
		ChordLP.Set(1800.f, 0.9f, Fs);
		HatHP.Set(7500.f, 0.8f, Fs);
		SnareBP.Set(1800.f, 0.9f, Fs);
		Calm = MakeUnique<CatCalm::FEngine>(Fs); // allocated here, never on the audio render path
	}
	void Post(TFunction<void()>&& C) { SynthCommand(MoveTemp(C)); }

	/** Switching away from an audible groove (including to None) fades it out linearly over FadeOutSeconds first,
	 *  so nothing is ever cut mid-note; the new groove then fades in. */
	void SetGroove(ECatGroove G, float V, float FadeOutSeconds)
	{
		PendingGroove = G;
		PendingVolume = G == ECatGroove::None ? 0.f : V;
		if (G == Groove)
		{
			bSwitching = false;
			TargetVolume = PendingVolume;
			return;
		}
		if (Groove == ECatGroove::None || Volume < 0.001f)
		{
			ApplyPending();
			return;
		}
		bSwitching = true;
		FadeStep = Volume / (FMath::Max(0.05f, FadeOutSeconds) * Fs);
	}

	virtual int32 GetDesiredNumSamplesToRenderPerCallback() const override { return 1024; }

	virtual int32 OnGenerateAudio(float* Out, int32 N) override
	{
		const float Dt = 1.f / Fs;
		const int32 Frames = N / Channels;
		for (int32 I = 0; I < Frames; ++I)
		{
			float L = 0.f, R = 0.f;
			RenderFrame(Dt, L, R);
			if (Channels == 2) { Out[2 * I] = L; Out[2 * I + 1] = R; }
			else { Out[I] = 0.5f * (L + R); }
		}
		for (int32 I = Frames * Channels; I < N; ++I) Out[I] = 0.f;
		return N;
	}

private:
	void ApplyPending()
	{
		bSwitching = false;
		if (PendingGroove != Groove)
		{
			Groove = PendingGroove;
			Step = -1;
			StepTime = 1e9f;
			Bar = 0;
			if (Groove == ECatGroove::Calm) Calm->Reset();
		}
		TargetVolume = PendingVolume;
	}

	FORCEINLINE void RenderFrame(float Dt, float& L, float& R)
	{
		if (bSwitching)
		{
			Volume -= FadeStep;
			if (Volume <= 0.f) { Volume = 0.f; ApplyPending(); }
		}
		else
		{
			// the calm piece swells in slowly; the grooves come in quicker
			const float Rate = Groove == ECatGroove::Calm ? 0.45f : 2.f;
			Volume += (TargetVolume - Volume) * FMath::Min(1.f, Dt * Rate);
		}
		if (Groove == ECatGroove::None || (Volume < 0.0005f && TargetVolume == 0.f))
		{
			return;
		}
		if (Groove == ECatGroove::Calm)
		{
			float CL, CR;
			Calm->Render(CL, CR);
			L = SoftClip(CL * Volume);
			R = SoftClip(CR * Volume);
			return;
		}
		const float Bpm = Groove == ECatGroove::Chiptune ? 140.f : Groove == ECatGroove::Breakbeat ? 128.f : Groove == ECatGroove::Studio ? 96.f : 108.f;
		const float StepDur = 60.f / Bpm / 4.f;
		StepTime += Dt;
		if (StepTime >= StepDur)
		{
			StepTime = 0.f;
			Step = (Step + 1) % 16;
			if (Step == 0) Bar = (Bar + 1) % 4;
			OnStep();
		}
		L = R = SoftClip(RenderSample(Dt) * Volume);
	}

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
	int32 Channels = 1;
	FRng Rng;
	TUniquePtr<CatCalm::FEngine> Calm;
	ECatGroove Groove = ECatGroove::None, PendingGroove = ECatGroove::None;
	int32 Step = -1, Bar = 0;
	float StepTime = 1e9f;
	float Volume = 0.f, TargetVolume = 0.f, PendingVolume = 0.f, FadeStep = 0.f;
	bool bSwitching = false;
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
	TSharedPtr<FCatMusicGenerator, ESPMode::ThreadSafe> G = MakeShared<FCatMusicGenerator, ESPMode::ThreadSafe>(P.SampleRate, P.NumChannels);
	G->SetGroove(Groove, Volume, 0.5f);
	FScopeLock L(&GenLock);
	Gen = G;
	return G;
}

TSharedPtr<FCatMusicGenerator, ESPMode::ThreadSafe> UCatMusicSynthComponent::GetGen() const
{
	FScopeLock L(&GenLock);
	return Gen.Pin();
}

void UCatMusicSynthComponent::SetStereo()
{
	NumChannels = 2;
}

void UCatMusicSynthComponent::SetGroove(ECatGroove InGroove, float InVolume, float FadeOutSeconds)
{
	Groove = InGroove;
	Volume = InVolume;
	if (auto G = GetGen())
	{
		TWeakPtr<FCatMusicGenerator, ESPMode::ThreadSafe> W = G;
		G->Post([W, InGroove, InVolume, FadeOutSeconds]() { if (auto P = W.Pin()) P->SetGroove(InGroove, InVolume, FadeOutSeconds); });
	}
}

ACatAudioEmitter::ACatAudioEmitter()
{
	PrimaryActorTick.bCanEverTick = false;
	Synth = CreateDefaultSubobject<UCatImpactSynthComponent>(TEXT("Synth"));
	RootComponent = Synth;
}
