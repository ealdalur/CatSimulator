// Small, allocation-free DSP toolkit used by the procedural cat voice, impact/foley and music generators.
#pragma once

#include "CoreMinimal.h"

namespace CatDSP
{
	constexpr float TwoPi = 6.283185307179586f;

	/** xorshift32 white noise. */
	struct FRng
	{
		uint32 S = 0x9E3779B9u;
		explicit FRng(uint32 Seed = 0x9E3779B9u) : S(Seed ? Seed : 1u) {}
		FORCEINLINE float Uni() { S ^= S << 13; S ^= S >> 17; S ^= S << 5; return (float)(S & 0xFFFFFF) / 16777216.f; }
		FORCEINLINE float Bi() { return Uni() * 2.f - 1.f; }
	};

	/** Topology-preserving-transform state variable filter (Zavalishin). */
	struct FSVF
	{
		float Ic1 = 0.f, Ic2 = 0.f, A1 = 0.f, A2 = 0.f, A3 = 0.f, K = 1.f;
		void Set(float Fc, float Q, float Fs)
		{
			const float F = FMath::Clamp(Fc, 10.f, 0.45f * Fs);
			const float G = FMath::Tan(PI * F / Fs);
			K = 1.f / FMath::Max(0.05f, Q);
			A1 = 1.f / (1.f + G * (G + K));
			A2 = G * A1;
			A3 = G * A2;
		}
		FORCEINLINE void Tick(float X, float& Lp, float& Bp, float& Hp)
		{
			const float V3 = X - Ic2;
			const float V1 = A1 * Ic1 + A2 * V3;
			const float V2 = Ic2 + A2 * Ic1 + A3 * V3;
			Ic1 = 2.f * V1 - Ic1;
			Ic2 = 2.f * V2 - Ic2;
			Lp = V2; Bp = V1; Hp = X - K * V1 - V2;
		}
		FORCEINLINE float LP(float X) { float L, B, H; Tick(X, L, B, H); return L; }
		FORCEINLINE float BP(float X) { float L, B, H; Tick(X, L, B, H); return B; }
		FORCEINLINE float HP(float X) { float L, B, H; Tick(X, L, B, H); return H; }
		void Reset() { Ic1 = Ic2 = 0.f; }
	};

	struct FOnePole
	{
		float Z = 0.f, A = 0.f;
		void Set(float Fc, float Fs) { A = FMath::Exp(-TwoPi * FMath::Clamp(Fc, 1.f, 0.45f * Fs) / Fs); }
		FORCEINLINE float LP(float X) { Z = X * (1.f - A) + Z * A; return Z; }
	};

	FORCEINLINE float PolyBlep(float T, float Dt)
	{
		if (T < Dt) { T /= Dt; return T + T - T * T - 1.f; }
		if (T > 1.f - Dt) { T = (T - 1.f) / Dt; return T * T + T + T + 1.f; }
		return 0.f;
	}

	/** Band-limited saw. */
	struct FSaw
	{
		float Phase = 0.f;
		FORCEINLINE float Next(float Freq, float Fs)
		{
			const float Dt = FMath::Clamp(Freq / Fs, 0.f, 0.45f);
			float V = 2.f * Phase - 1.f - PolyBlep(Phase, Dt);
			Phase += Dt;
			if (Phase >= 1.f) Phase -= 1.f;
			return V;
		}
	};

	/** Band-limited pulse with variable duty. */
	struct FPulse
	{
		float Phase = 0.f;
		FORCEINLINE float Next(float Freq, float Duty, float Fs)
		{
			const float Dt = FMath::Clamp(Freq / Fs, 0.f, 0.45f);
			float V = Phase < Duty ? 1.f : -1.f;
			V += PolyBlep(Phase, Dt);
			float T2 = Phase - Duty + 1.f; if (T2 >= 1.f) T2 -= 1.f;
			V -= PolyBlep(T2, Dt);
			Phase += Dt;
			if (Phase >= 1.f) Phase -= 1.f;
			return V;
		}
	};

	struct FSine
	{
		float Phase = 0.f;
		FORCEINLINE float Next(float Freq, float Fs)
		{
			const float V = FMath::Sin(TwoPi * Phase);
			Phase += Freq / Fs;
			Phase -= FMath::FloorToFloat(Phase);
			return V;
		}
	};

	/** Two-pole resonator for modal synthesis. */
	struct FMode
	{
		float B1 = 0.f, B2 = 0.f, Gain = 0.f, Y1 = 0.f, Y2 = 0.f;
		void Set(float Freq, float Decay, float InGain, float Fs)
		{
			const float F = FMath::Clamp(Freq, 20.f, 0.45f * Fs);
			const float R = FMath::Exp(-1.f / (FMath::Max(0.002f, Decay) * Fs));
			B1 = 2.f * R * FMath::Cos(TwoPi * F / Fs);
			B2 = -R * R;
			Gain = InGain * (1.f - R * R);
			Y1 = Y2 = 0.f;
		}
		FORCEINLINE float Tick(float X)
		{
			const float Y = Gain * X + B1 * Y1 + B2 * Y2;
			Y2 = Y1; Y1 = Y;
			return Y;
		}
	};

	/** Karplus-Strong plucked string (fixed max length, no allocation at runtime). */
	struct FPluck
	{
		static constexpr int32 MaxLen = 2048;
		float Buf[MaxLen];
		int32 Len = 100, Idx = 0;
		float Damp = 0.5f, Last = 0.f, Level = 0.f;
		FPluck() { FMemory::Memzero(Buf, sizeof(Buf)); }
		void Pluck(float Freq, float Fs, float Bright, float Amp, FRng& R)
		{
			Len = FMath::Clamp((int32)(Fs / FMath::Max(30.f, Freq)), 2, MaxLen - 1);
			Damp = FMath::Clamp(0.5f - 0.45f * (1.f - Bright), 0.05f, 0.5f);
			float Lp = 0.f;
			for (int32 I = 0; I < Len; ++I)
			{
				const float N = R.Bi();
				Lp += (N - Lp) * (0.25f + 0.75f * Bright);
				Buf[I] = Lp * Amp;
			}
			Idx = 0;
			Level = Amp;
		}
		FORCEINLINE float Tick()
		{
			const int32 Nx = (Idx + 1) % Len;
			const float Out = Buf[Idx];
			Buf[Idx] = 0.996f * ((1.f - Damp) * Buf[Idx] + Damp * Buf[Nx]);
			Idx = Nx;
			return Out;
		}
	};

	FORCEINLINE float SmoothStep(float E0, float E1, float X)
	{
		const float T = FMath::Clamp((X - E0) / FMath::Max(1e-6f, E1 - E0), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	FORCEINLINE float SoftClip(float X)
	{
		const float C = FMath::Clamp(X, -1.5f, 1.5f);
		return C - C * C * C / 6.75f; // cubic soft clip, unity slope at 0, saturates at +-1
	}

	FORCEINLINE float MidiToHz(float Note) { return 440.f * FMath::Pow(2.f, (Note - 69.f) / 12.f); }
}
