#include "CatMotionProbe.h"
#include "CatAIController.h"
#include "CatAnimInstance.h"
#include "CatCharacter.h"
#include "CatLoadingSubsystem.h"
#include "CatSelectionSubsystem.h"
#include "CatSpringArmComponent.h"
#include "CatStairRamps.h"
#include "CatTypes.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

namespace CatMotionProbeCfg
{
	constexpr float Settle = 0.4f;
	constexpr float OrbitTime = 6.f;
}

bool UCatMotionProbe::ShouldCreateSubsystem(UObject* Outer) const
{
	return FParse::Param(FCommandLine::Get(), TEXT("CatMotionProbe")) && Super::ShouldCreateSubsystem(Outer);
}

ACatCharacter* UCatMotionProbe::PlayerCat() const
{
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	return PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
}

void UCatMotionProbe::PlaceCat(ACatCharacter* C, const FVector& Feet, float Yaw, float CamPitch)
{
	if (!C)
	{
		return;
	}
	const float Half = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	C->SetActorLocationAndRotation(Feet + FVector(0, 0, Half + 3.f), FRotator(0.f, Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
	UCharacterMovementComponent* M = C->GetCharacterMovement();
	M->StopMovementImmediately();
	M->SetMovementMode(MOVE_Falling);
	if (APlayerController* PC = Cast<APlayerController>(C->GetController()))
	{
		PC->SetControlRotation(FRotator(CamPitch, Yaw, 0.f));
	}
}

bool UCatMotionProbe::FloorAt(const FVector& At, FVector& OutFeet) const
{
	// the visible floor (the steps themselves, not the ramps)
	FCollisionQueryParams Q(SCENE_QUERY_STAT(CatMotionFloor), false);
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		Q.AddIgnoredActor(*It);
	}
	FHitResult H;
	if (!GetWorld()->LineTraceSingleByChannel(H, At + FVector(0, 0, 50.f), At - FVector(0, 0, 80.f), ECC_Visibility, Q) || H.ImpactNormal.Z < 0.6f)
	{
		return false;
	}
	OutFeet = H.ImpactPoint;
	return true;
}

void UCatMotionProbe::BuildCases()
{
	const UCatStairRampSubsystem* SR = UCatStairRampSubsystem::Get(this);
	const TArray<FCatStairFlight> None;
	const TArray<FCatStairFlight>& Flights = SR ? SR->GetFlights() : None;
	int32 Stride = 3;
	FParse::Value(FCommandLine::Get(), TEXT("CatMotionFlights="), Stride);
	Stride = FMath::Max(1, Stride);
	for (int32 I = 0; I < Flights.Num(); ++I)
	{
		// every Nth flight, and always the last two (the exporter finds the hero house's flights last)
		if (I % Stride != 0 && I < Flights.Num() - 2)
		{
			continue;
		}
		const FCatStairFlight& F = Flights[I];
		const float Run = (float)FVector::Dist2D(F.Bottom, F.Top);
		const float Walk = 2.f + 3.f * Run / 280.f;
		const FString Nm = FString::Printf(TEXT("%s (%d x %.0f/%.0f cm, %.0f deg)"), *F.Name, F.Treads, F.RiseCm, F.RunCm, F.SlopeDeg);
		const float UpYaw = (float)F.UpDir.Rotation().Yaw;
		FCase Up;
		Up.Kind = TEXT("stairs_up");
		Up.Name = Nm;
		Up.Feet = F.Bottom;
		Up.Yaw = UpYaw;
		Up.Dir = F.UpDir;
		Up.Goal = F.Top;
		Up.bGoal = true;
		Up.Duration = Walk;
		Cases.Add(Up);
		FCase Down = Up;
		Down.Kind = TEXT("stairs_down");
		Down.Feet = F.Top;
		Down.Yaw = UpYaw + 180.f;
		Down.Dir = -F.UpDir;
		Down.Goal = F.Bottom;
		Cases.Add(Down);
		for (const float Turn : { 0.f, 90.f })
		{
			FCase Stand;
			Stand.Kind = TEXT("stairs_stand");
			Stand.Name = Nm + (Turn == 0.f ? TEXT(" facing up") : TEXT(" across"));
			Stand.Feet = FMath::Lerp(F.Bottom, F.Top, 0.5f);
			Stand.Yaw = UpYaw + Turn;
			Stand.Duration = 3.f;
			Cases.Add(Stand);
		}
		if ((I / Stride) % 2 == 0 || I >= Flights.Num() - 2)
		{
			// the camera orbits on the stairs (walls, the rail, the steps above) and at their foot
			for (const float At : { 0.f, 0.6f })
			{
				FCase O;
				O.Kind = TEXT("cam_orbit");
				O.Name = Nm + (At == 0.f ? TEXT(" foot") : TEXT(" on the flight"));
				O.Feet = FMath::Lerp(F.Bottom, F.Top, At);
				O.Yaw = UpYaw;
				O.bOrbit = true;
				O.Duration = CatMotionProbeCfg::Settle + CatMotionProbeCfg::OrbitTime;
				Cases.Add(O);
			}
		}
	}
	if (ACatCharacter* P = PlayerCat())
	{
		// open ground: nothing within a boom's length (the lawns and streets around the house), for the fast orbit
		const FVector Start = P->GetActorLocation();
		FCollisionQueryParams Q(SCENE_QUERY_STAT(CatMotionOpen), false);
		for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
		{
			Q.AddIgnoredActor(*It);
		}
		int32 Found = 0, NoFloor = 0, Roof = 0, Busy = 0, Covered = 0;
		for (float R = 600.f; R <= 6000.f && Found < 3; R += 300.f)
		{
			for (int32 A = 0; A < 16 && Found < 3; ++A)
			{
				const FVector At = Start + FRotator(0.f, 22.5f * (float)A, 0.f).Vector() * R;
				FVector Feet;
				if (!FloorAt(At, Feet))
				{
					++NoFloor;
					continue;
				}
				if (Feet.Z > Start.Z + 60.f)
				{
					++Roof;
					continue;
				}
				if (GetWorld()->OverlapAnyTestByChannel(Feet + FVector(0, 0, 200.f), FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(160.f), Q))
				{
					++Busy;
					continue;
				}
				FHitResult Up;
				if (GetWorld()->LineTraceSingleByChannel(Up, Feet + FVector(0, 0, 20.f), Feet + FVector(0, 0, 800.f), ECC_Visibility, Q))
				{
					++Covered; // under a roof or a tree
					continue;
				}
				FCase O;
				O.Kind = TEXT("cam_open");
				O.Name = FString::Printf(TEXT("open ground @ (%.0f %.0f %.0f)"), Feet.X, Feet.Y, Feet.Z);
				O.Feet = Feet;
				O.Yaw = 22.5f * (float)A;
				O.bOrbit = true;
				O.bFast = true;
				O.Duration = CatMotionProbeCfg::Settle + CatMotionProbeCfg::OrbitTime;
				Cases.Add(O);
				++Found;
			}
		}
		UE_LOG(LogCatSim, Log, TEXT("Motion probe: open ground: %d found (rejected: %d no floor, %d roofs, %d near things, %d covered)"), Found, NoFloor, Roof, Busy, Covered);
		// and where the game starts: the family room by the couch
		FCase O;
		O.Kind = TEXT("cam_orbit");
		O.Name = TEXT("start spot");
		O.Feet = P->GetActorLocation() - FVector(0, 0, P->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		O.Yaw = P->GetActorRotation().Yaw;
		O.bOrbit = true;
		O.Duration = CatMotionProbeCfg::Settle + CatMotionProbeCfg::OrbitTime;
		Cases.Add(O);
	}
	FString Kinds;
	if (FParse::Value(FCommandLine::Get(), TEXT("CatMotionKinds="), Kinds, false) && !Kinds.IsEmpty())
	{
		TArray<FString> Keep;
		Kinds.ParseIntoArray(Keep, TEXT(","), true);
		Cases.RemoveAll([&Keep](const FCase& C) { return !Keep.Contains(C.Kind); });
	}
	UE_LOG(LogCatSim, Log, TEXT("Motion probe: %d flights, %d cases per mode"), Flights.Num(), Cases.Num());
}

void UCatMotionProbe::BeginMode(int32 NewMode)
{
	Mode = NewMode;
	Index = 0;
	if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("cat.MotionFixes")))
	{
		V->Set(Mode, ECVF_SetByCode);
	}
	UE_LOG(LogCatSim, Log, TEXT("Motion probe: ===== cat.MotionFixes %d ====="), Mode);
}

void UCatMotionProbe::StartCase()
{
	if (!Cases.IsValidIndex(Index))
	{
		if (Mode == 0)
		{
			BeginMode(1);
			return;
		}
		WriteReport();
		Stage = 3;
		if (FParse::Param(FCommandLine::Get(), TEXT("CatMotionQuit")))
		{
			FPlatformMisc::RequestExit(false, TEXT("CatMotionProbe"));
		}
		return;
	}
	const FCase& C = Cases[Index];
	Cur = FResult();
	Cur.Kind = C.Kind;
	Cur.Name = C.Name;
	Cur.Mode = Mode;
	ACatCharacter* P = PlayerCat();
	if (!P)
	{
		return;
	}
	// the other cats hold still where they are
	for (TActorIterator<ACatCharacter> It(GetWorld()); It; ++It)
	{
		if (*It != P)
		{
			if (ACatAIController* AI = Cast<ACatAIController>(It->GetController()))
			{
				AI->bHoldForScript = true;
				AI->StopMovement();
			}
		}
	}
	P->SetCrouchHeld(false);
	P->SetSprinting(false);
	P->SetWalking(false);
	P->ReturnToLocomotion(0.f);
	FVector Feet;
	if (!FloorAt(C.Feet, Feet))
	{
		Cur.bSkipped = true;
		Results.Add(Cur);
		++Index;
		return;
	}
	PlaceCat(P, Feet, C.Yaw, C.bOrbit ? -10.f : -15.f);
	Pitch.Reset();
	CamZ.Reset();
	bHasLastCam = false;
	CaseTime = 0.f;
	bLive = true;
}

void UCatMotionProbe::MeasureFrame(float Dt)
{
	const FCase& C = Cases[Index];
	ACatCharacter* P = PlayerCat();
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!P || !PC)
	{
		return;
	}
	const UCharacterMovementComponent* M = P->GetCharacterMovement();
	const FVector Loc = P->GetActorLocation();
	const FVector Feet = Loc - FVector(0, 0, P->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	if (C.bGoal && !Cur.bReached && FVector::Dist2D(Feet, C.Goal) < 35.f && FMath::Abs(Feet.Z - C.Goal.Z) < 20.f)
	{
		Cur.bReached = true;
		Cur.TimeToGoal = CaseTime;
	}
	if (!C.Dir.IsNearlyZero() && !Cur.bReached && M->Velocity.Size2D() < 30.f && CaseTime > CatMotionProbeCfg::Settle + 0.4f)
	{
		Cur.StuckS += Dt;
	}
	if (M->IsFalling())
	{
		Cur.AirS += Dt;
	}
	if (const UCatAnimInstance* A = P->GetCatAnim())
	{
		Pitch.Add(A->GetPelvisPitch());
	}
	const FVector Cam = PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraLocation() : FVector::ZeroVector;
	CamZ.Add((float)Cam.Z);
	if (bHasLastCam && (float)FVector::Dist(Cam, LastCam) > Cur.MaxCamMove)
	{
		Cur.MaxCamMove = (float)FVector::Dist(Cam, LastCam);
		const UCatSpringArmComponent* Arm = Cast<UCatSpringArmComponent>(P->CameraArm);
		Cur.MaxMoveAt = FString::Printf(TEXT("t %.2f dz %.0f feet z %.0f mode %d arm %.0f frac %.2f swing %.0f rise %.0f"), CaseTime, Cam.Z - LastCam.Z, Feet.Z, (int32)M->MovementMode,
			Arm ? Arm->TargetArmLength : 0.f, Arm ? Arm->GetCollisionFraction() : -1.f, Arm ? Arm->GetSwing() : -1.f, Arm ? Arm->GetRise() : -1.f);
	}
	LastCam = Cam;
	bHasLastCam = true;
	if (C.bOrbit)
	{
		// against the plain engine boom: on frames where its trace is clear, the boom length should be the same, and the
		// camera's pitch should be the player's
		if (const UCatSpringArmComponent* Arm = Cast<UCatSpringArmComponent>(P->CameraArm))
		{
			const FRotator CR = PC->GetControlRotation();
			const FVector O = Arm->GetComponentLocation();
			const FVector Plain = O - CR.Vector() * Arm->TargetArmLength + FRotationMatrix(CR).TransformVector(Arm->SocketOffset);
			FCollisionQueryParams Q(SCENE_QUERY_STAT(CatMotionPlain), false, P);
			FHitResult H;
			if (!GetWorld()->SweepSingleByChannel(H, O, Plain, FQuat::Identity, Arm->ProbeChannel, FCollisionShape::MakeSphere(Arm->ProbeSize), Q))
			{
				const float Pump = FMath::Abs((float)FVector::Dist(Cam, O) - (float)FVector::Dist(Plain, O));
				if (Pump > Cur.PumpMax)
				{
					Cur.PumpAt = FString::Printf(TEXT("t %.2f pitch %.0f len %.0f/%.0f frac %.2f pre %.2f lift %.0f swing %.0f rise %.0f %s"), CaseTime, CR.Pitch,
						FVector::Dist(Cam, O), FVector::Dist(Plain, O), Arm->GetCollisionFraction(), Arm->GetPreFraction(), Arm->GetLift(), Arm->GetSwing(),
						Arm->GetRise(), Arm->IsSteering() ? TEXT("steer") : TEXT("auto"));
				}
				Cur.PumpMax = FMath::Max(Cur.PumpMax, Pump);
				Cur.PumpSum += Pump;
				++Cur.NOpen;
			}
			if (PC->PlayerCameraManager)
			{
				const FRotator CamR = PC->PlayerCameraManager->GetCameraRotation();
				// against this frame's or last frame's input (the camera may take the input a frame later), and not on the case's
				// first frames (the probe has just jumped the view)
				float Steal = FMath::Min(FMath::Abs(FMath::FindDeltaAngleDegrees(CamR.Pitch, CR.Pitch)), FMath::Abs(FMath::FindDeltaAngleDegrees(CamR.Pitch, Cur.LastCtrlPitch)));
				Cur.LastCtrlPitch = CR.Pitch;
				if (CaseTime < CatMotionProbeCfg::Settle + 0.15f)
				{
					Steal = 0.f;
				}
				if (Steal > Cur.PitchStealMax)
				{
					Cur.StealAt = FString::Printf(TEXT("t %.2f ctrl %.1f cam %.1f arm %.1f rise %.0f swing %.0f %s"), CaseTime, CR.Pitch, CamR.Pitch,
						Arm->GetComponentRotation().Pitch, Arm->GetRise(), Arm->GetSwing(), Arm->IsSteering() ? TEXT("steer") : TEXT("auto"));
				}
				Cur.PitchStealMax = FMath::Max(Cur.PitchStealMax, Steal);
			}
		}
	}
	const float Clear = P->CameraClearanceAt(Cam);
	Cur.MinClearance = FMath::Min(Cur.MinClearance, Clear);
	Cur.FramesInside += Clear < 0.f ? 1 : 0;
	if (const UCatSpringArmComponent* Arm = Cast<UCatSpringArmComponent>(P->CameraArm))
	{
		Cur.FramesHidden += Arm->IsHidingCat() ? 1 : 0;
	}
	++Cur.Frames;
}

void UCatMotionProbe::EndCase()
{
	ACatCharacter* P = PlayerCat();
	// tilt jitter: second differences per frame, and direction reversals of more than 0.75 deg
	double J2 = 0.0;
	int32 NJ = 0;
	for (int32 I = 2; I < Pitch.Num(); ++I)
	{
		const float D2 = Pitch[I] - 2.f * Pitch[I - 1] + Pitch[I - 2];
		J2 += D2 * D2;
		++NJ;
	}
	Cur.PitchJitter = NJ ? (float)FMath::Sqrt(J2 / NJ) : 0.f;
	float Ext = Pitch.Num() ? Pitch[0] : 0.f;
	int32 Dir = 0;
	for (int32 I = 1; I < Pitch.Num(); ++I)
	{
		const float D = Pitch[I] - Ext;
		if (Dir >= 0 && D < -0.75f) { Cur.PitchReversals += Dir > 0 ? 1 : 0; Dir = -1; Ext = Pitch[I]; }
		else if (Dir <= 0 && D > 0.75f) { Cur.PitchReversals += Dir < 0 ? 1 : 0; Dir = 1; Ext = Pitch[I]; }
		else if ((Dir > 0 && Pitch[I] > Ext) || (Dir < 0 && Pitch[I] < Ext)) { Ext = Pitch[I]; }
	}
	const int32 Tail = FMath::Min(Pitch.Num(), 60);
	if (Tail > 1)
	{
		float Lo = 1e9f, Hi = -1e9f;
		for (int32 I = Pitch.Num() - Tail; I < Pitch.Num(); ++I)
		{
			Lo = FMath::Min(Lo, Pitch[I]);
			Hi = FMath::Max(Hi, Pitch[I]);
		}
		Cur.PitchSpan = Hi - Lo;
	}
	double C2 = 0.0;
	int32 NC = 0;
	for (int32 I = 2; I < CamZ.Num(); ++I)
	{
		const float D2 = CamZ[I] - 2.f * CamZ[I - 1] + CamZ[I - 2];
		C2 += D2 * D2;
		++NC;
		Cur.CamJerkMax = FMath::Max(Cur.CamJerkMax, FMath::Abs(D2));
	}
	Cur.CamJerkRms = NC ? (float)FMath::Sqrt(C2 / NC) : 0.f;
	for (int32 I = 2; I + 2 < CamZ.Num(); ++I)
	{
		Cur.CamStepMax = FMath::Max(Cur.CamStepMax, FMath::Abs(CamZ[I] - 0.5f * (CamZ[I - 2] + CamZ[I + 2])));
	}
	if (P)
	{
		const FVector L = P->GetActorLocation();
		Cur.EndState = FString::Printf(TEXT("pump max %.1f mean %.1f cm over %d open frames, pitch steal %.1f deg [pump at %s] [steal at %s] | mode %d at (%.0f %.0f %.0f); max move at %s"),
			Cur.PumpMax, Cur.NOpen ? Cur.PumpSum / Cur.NOpen : 0.f, Cur.NOpen, Cur.PitchStealMax, *Cur.PumpAt, *Cur.StealAt, (int32)P->GetCharacterMovement()->MovementMode, L.X, L.Y, L.Z, *Cur.MaxMoveAt);
	}
	UE_LOG(LogCatSim, Log, TEXT("Motion probe: [fixes %d] %-12s %-62s %s t %4.1f stuck %4.1f air %4.1f | tilt jit %5.2f rev %2d span %5.1f | cam jerk %5.2f max %5.1f step %5.1f | clear %6.1f inside %3d hidden %3d move %5.1f | %d fr | %s"),
		Mode, *Cur.Kind, *Cur.Name, Cases[Index].bGoal ? (Cur.bReached ? TEXT("REACHED") : TEXT("FAILED ")) : TEXT("       "), Cur.TimeToGoal, Cur.StuckS, Cur.AirS,
		Cur.PitchJitter, Cur.PitchReversals, Cur.PitchSpan, Cur.CamJerkRms, Cur.CamJerkMax, Cur.CamStepMax,
		Cur.MinClearance, Cur.FramesInside, Cur.FramesHidden, Cur.MaxCamMove, Cur.Frames, *Cur.EndState);
	Results.Add(Cur);
	if (P)
	{
		P->GetCharacterMovement()->StopMovementImmediately();
	}
	++Index;
	bLive = false;
}

void UCatMotionProbe::WriteReport()
{
	auto Esc = [](const FString& S) { return S.Replace(TEXT("\\"), TEXT("\\\\")).Replace(TEXT("\""), TEXT("\\\"")); };
	FString J = TEXT("{\n  \"cases\": [\n");
	for (int32 I = 0; I < Results.Num(); ++I)
	{
		const FResult& R = Results[I];
		J += FString::Printf(TEXT("    {\"kind\": \"%s\", \"name\": \"%s\", \"fixes\": %d, \"skipped\": %s, \"reached\": %s, \"time_s\": %.2f, \"stuck_s\": %.2f, \"air_s\": %.2f, \"tilt_jitter_deg\": %.3f, \"tilt_reversals\": %d, \"tilt_span_deg\": %.2f, \"cam_jerk_rms_cm\": %.3f, \"cam_jerk_max_cm\": %.2f, \"cam_step_max_cm\": %.2f, \"min_clearance_cm\": %.1f, \"frames_inside\": %d, \"frames_hidden\": %d, \"max_cam_move_cm\": %.1f, \"frames\": %d, \"end\": \"%s\"}%s\n"),
			*R.Kind, *Esc(R.Name), R.Mode, R.bSkipped ? TEXT("true") : TEXT("false"), R.bReached ? TEXT("true") : TEXT("false"), R.TimeToGoal, R.StuckS, R.AirS,
			R.PitchJitter, R.PitchReversals, R.PitchSpan, R.CamJerkRms, R.CamJerkMax, R.CamStepMax, R.MinClearance, R.FramesInside, R.FramesHidden, R.MaxCamMove, R.Frames,
			*Esc(R.EndState), I + 1 < Results.Num() ? TEXT(",") : TEXT(""));
	}
	J += TEXT("  ],\n  \"summary\": {\n");
	TArray<FString> Kinds;
	for (const FResult& R : Results)
	{
		Kinds.AddUnique(R.Kind);
	}
	for (int32 K = 0; K < Kinds.Num(); ++K)
	{
		J += FString::Printf(TEXT("    \"%s\": {"), *Kinds[K]);
		for (int32 M = 0; M < 2; ++M)
		{
			int32 N = 0, Reached = 0, Inside = 0, Hidden = 0, Rev = 0;
			float Stuck = 0.f, Air = 0.f, Jit = 0.f, JitMax = 0.f, Span = 0.f, SpanMax = 0.f, Jerk = 0.f, JerkMax = 0.f, StepMax = 0.f, Clear = 1000.f, Move = 0.f, T = 0.f;
			int32 NT = 0;
			for (const FResult& R : Results)
			{
				if (R.Kind != Kinds[K] || R.Mode != M || R.bSkipped)
				{
					continue;
				}
				++N;
				Reached += R.bReached ? 1 : 0;
				if (R.bReached) { T += R.TimeToGoal; ++NT; }
				Stuck += R.StuckS;
				Air += R.AirS;
				Jit += R.PitchJitter;
				JitMax = FMath::Max(JitMax, R.PitchJitter);
				Rev += R.PitchReversals;
				Span += R.PitchSpan;
				SpanMax = FMath::Max(SpanMax, R.PitchSpan);
				Jerk += R.CamJerkRms;
				JerkMax = FMath::Max(JerkMax, R.CamJerkMax);
				StepMax = FMath::Max(StepMax, R.CamStepMax);
				Clear = FMath::Min(Clear, R.MinClearance);
				Inside += R.FramesInside;
				Hidden += R.FramesHidden;
				Move = FMath::Max(Move, R.MaxCamMove);
			}
			const float Nf = (float)FMath::Max(1, N);
			J += FString::Printf(TEXT("\"%s\": {\"n\": %d, \"reached\": %d, \"time_mean_s\": %.2f, \"stuck_s\": %.1f, \"air_s\": %.1f, \"tilt_jitter_mean\": %.3f, \"tilt_jitter_max\": %.3f, \"tilt_reversals\": %d, \"tilt_span_mean\": %.2f, \"tilt_span_max\": %.2f, \"cam_jerk_rms_mean\": %.3f, \"cam_jerk_max\": %.2f, \"cam_step_max\": %.2f, \"min_clearance\": %.1f, \"frames_inside\": %d, \"frames_hidden\": %d, \"max_cam_move\": %.1f}%s"),
				M == 0 ? TEXT("fixes_off") : TEXT("fixes_on"), N, Reached, NT ? T / NT : 0.f, Stuck, Air, Jit / Nf, JitMax, Rev, Span / Nf, SpanMax, Jerk / Nf, JerkMax, StepMax, Clear, Inside, Hidden, Move,
				M == 0 ? TEXT(", ") : TEXT(""));
			UE_LOG(LogCatSim, Log, TEXT("Motion probe: SUMMARY %-12s fixes %d  n %2d  reached %2d  t %4.1f  stuck %5.1f s  air %5.1f s | tilt jit %5.2f (max %5.2f) rev %3d span %5.1f (max %5.1f) | cam jerk %5.2f max %5.1f step %5.1f | clear %6.1f inside %4d hidden %4d move %5.1f"),
				*Kinds[K], M, N, Reached, NT ? T / NT : 0.f, Stuck, Air, Jit / Nf, JitMax, Rev, Span / Nf, SpanMax, Jerk / Nf, JerkMax, StepMax, Clear, Inside, Hidden, Move);
		}
		J += K + 1 < Kinds.Num() ? TEXT("},\n") : TEXT("}\n");
	}
	J += TEXT("  }\n}\n");
	const FString Path = FPaths::ProjectSavedDir() / TEXT("MotionProbe/report.json");
	FFileHelper::SaveStringToFile(J, *Path);
	UE_LOG(LogCatSim, Log, TEXT("Motion probe: done, report %s"), *FPaths::ConvertRelativePathToFull(Path));
}

void UCatMotionProbe::Tick(float Dt)
{
	Super::Tick(Dt);
	UWorld* W = GetWorld();
	Time += Dt;
	switch (Stage)
	{
	case 0:
		if (!UCatLoadingSubsystem::IsLoading(this) && Time > 3.f)
		{
			UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
			if (S && S->IsActive())
			{
				S->Confirm(W->GetFirstPlayerController(), 1);
				Stage = 1;
				Time = 0.f;
			}
		}
		break;
	case 1:
		if (Time > 3.f && PlayerCat())
		{
			BuildCases();
			BeginMode(FParse::Param(FCommandLine::Get(), TEXT("CatMotionFixesOnly")) ? 1 : 0);
			Stage = 2;
		}
		break;
	case 2:
	{
		if (!bLive)
		{
			StartCase();
			break;
		}
		CaseTime += Dt;
		const FCase& C = Cases[Index];
		ACatCharacter* P = PlayerCat();
		if (P && CaseTime > CatMotionProbeCfg::Settle)
		{
			if (!C.Dir.IsNearlyZero())
			{
				P->AddMovementInput(C.Dir, 1.f);
			}
			if (C.bOrbit)
			{
				if (APlayerController* PC = Cast<APlayerController>(P->GetController()))
				{
					const float T = (CaseTime - CatMotionProbeCfg::Settle) / CatMotionProbeCfg::OrbitTime;
					const float PitchDeg = C.bFast ? FMath::Lerp(-60.f, 40.f, 0.5f - 0.5f * FMath::Cos(T * 6.f * PI))
						: FMath::Lerp(-5.f, -45.f, 0.5f - 0.5f * FMath::Cos(T * 4.f * PI));
					PC->SetControlRotation(FRotator(PitchDeg, C.Yaw + (C.bFast ? 720.f : 360.f) * T, 0.f));
				}
			}
			MeasureFrame(Dt);
		}
		const bool bDoneEarly = C.bGoal && Cur.bReached && CaseTime > Cur.TimeToGoal + 0.8f;
		if (CaseTime >= C.Duration || bDoneEarly)
		{
			EndCase();
		}
		break;
	}
	default:
		break;
	}
}
