#include "CatHUDWidget.h"
#include "CatPlayerController.h"
#include "CatCharacter.h"
#include "CatCombatComponent.h"
#include "CatJumpComponent.h"
#include "CatEventSubsystem.h"
#include "CatGraphicsSubsystem.h"
#include "CatDemoSubsystem.h"
#include "CatSelectionSubsystem.h"
#include "Blueprint/WidgetLayoutLibrary.h"
#include "Engine/World.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "CatHUD"

void UCatHUDWidget::NativeConstruct()
{
	Super::NativeConstruct();
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		ToastHandle = Ev->OnToast.AddUObject(this, &UCatHUDWidget::PushToast);
	}
}

void UCatHUDWidget::NativeDestruct()
{
	if (UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this))
	{
		Ev->OnToast.Remove(ToastHandle);
	}
	Super::NativeDestruct();
}

void UCatHUDWidget::PushToast(const FText& Message, float Duration)
{
	const double Now = GetWorld() ? GetWorld()->GetRealTimeSeconds() : 0.0;
	Toasts.Add({ Message, Now + Duration });
	if (Toasts.Num() > 3)
	{
		Toasts.RemoveAt(0);
	}
}

ACatPlayerController* UCatHUDWidget::CatPC() const
{
	return Cast<ACatPlayerController>(GetOwningPlayer());
}

int32 UCatHUDWidget::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
	FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	const int32 Layer = Super::NativePaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId, InWidgetStyle, bParentEnabled);
	return PaintJumpTrajectory(AllottedGeometry, OutDrawElements, Layer + 1) ? Layer + 1 : Layer;
}

bool UCatHUDWidget::PaintJumpTrajectory(const FGeometry& Geometry, FSlateWindowElementList& Out, int32 Layer) const
{
	const ACatPlayerController* PC = CatPC();
	const ACatCharacter* C = PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
	const UCatJumpComponent* J = C ? C->JumpComp.Get() : nullptr;
	if (!J || !J->HasTrajectory() || J->GetTrajectory().Num() < 2)
	{
		return false;
	}
	const TArray<FVector>& Path = J->GetTrajectory();
	// cool white for a tap, warming to amber at a full charge
	const FLinearColor Tint = FMath::Lerp(FLinearColor(0.92f, 0.96f, 1.f), FLinearColor(1.f, 0.62f, 0.18f), J->GetCharge01());
	const FPaintGeometry PG = Geometry.ToPaintGeometry();
	TArray<FVector2f> Pts;
	TArray<FLinearColor> Cols, Shadow;
	auto Flush = [&]()
	{
		if (Pts.Num() >= 2)
		{
			FSlateDrawElement::MakeLines(Out, Layer, PG, Pts, Shadow, ESlateDrawEffect::None, FLinearColor::White, true, 5.f);
			FSlateDrawElement::MakeLines(Out, Layer, PG, Pts, Cols, ESlateDrawEffect::None, FLinearColor::White, true, 2.5f);
		}
		Pts.Reset();
		Cols.Reset();
		Shadow.Reset();
	};
	// Seen from behind, the arc lies along the view and collapses into a vertical stroke. For display only, slide its
	// start out to the side (the side the camera sits on) and blend back to the true path by the end, so the arc reads
	// as a parabola and still ends exactly where the cat lands. The more the camera looks along the jump, the bigger the
	// slide; a camera looking from the side already sees the real curve, so it gets none.
	const FVector From = Path[0];
	const FVector To = Path.Last();
	const FVector Along = (To - From).GetSafeNormal2D();
	FRotator ViewYaw(0.f, PC->GetControlRotation().Yaw, 0.f);
	if (PC->PlayerCameraManager)
	{
		ViewYaw.Yaw = PC->PlayerCameraManager->GetCameraRotation().Yaw;
	}
	const FVector ViewFwd = ViewYaw.Vector();
	const FVector ViewRight = FRotationMatrix(ViewYaw).GetUnitAxis(EAxis::Y);
	FVector Side = Along.IsNearlyZero() ? ViewRight : FVector::CrossProduct(FVector::UpVector, Along);
	if (FVector::DotProduct(Side, ViewRight) < 0.f)
	{
		Side = -Side;
	}
	const float Align = Along.IsNearlyZero() ? 1.f : FMath::Abs(FVector::DotProduct(Along, ViewFwd));
	const float Slide = FMath::Clamp(0.15f * FVector::Dist2D(From, To), 6.f, 20.f) * FMath::SmoothStep(0.5f, 0.95f, Align);
	const float LastIdx = (float)FMath::Max(1, Path.Num() - 1);

	// Clip the path against a plane a little in front of the camera. Looking up steeply, the floor pushes the camera in
	// low and close behind the cat, so the start of the path is at or behind the camera: a point behind it has no screen
	// position and one a hair in front of it projects far off screen, which broke or wildly stretched the line until the
	// camera moved. Cutting each segment at the plane keeps the visible part exact.
	FVector CamLoc = C->GetActorLocation();
	FVector CamFwd = ViewFwd;
	if (PC->PlayerCameraManager)
	{
		CamLoc = PC->PlayerCameraManager->GetCameraLocation();
		CamFwd = PC->PlayerCameraManager->GetCameraRotation().Vector();
	}
	constexpr float NearCm = 12.f;
	auto Depth = [&](const FVector& P) { return (float)FVector::DotProduct(P - CamLoc, CamFwd) - NearCm; };
	auto AddPoint = [&](const FVector& P, float AtLen)
	{
		FVector2D S;
		if (!UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(PC, P, S, true))
		{
			Flush();
			return;
		}
		// fade in over the first 12 cm so the line's start does not jump out abruptly
		const float A = FMath::Clamp(AtLen / 12.f, 0.f, 1.f);
		Pts.Add(FVector2f((float)S.X, (float)S.Y));
		Cols.Add(FLinearColor(Tint.R, Tint.G, Tint.B, A));
		Shadow.Add(FLinearColor(0.f, 0.f, 0.f, 0.45f * A));
	};
	float Len = 0.f, PrevLen = 0.f, PrevD = 0.f;
	FVector PrevP = FVector::ZeroVector;
	for (int32 I = 0; I < Path.Num(); ++I)
	{
		Len += I > 0 ? FVector::Dist(Path[I - 1], Path[I]) : 0.f;
		// points are evenly spaced in time, so I / LastIdx is the fraction of the flight
		const FVector P = Path[I] + Side * (Slide * (1.f - (float)I / LastIdx));
		const float D = Depth(P);
		if (I == 0)
		{
			if (D >= 0.f)
			{
				AddPoint(P, Len);
			}
		}
		else if (PrevD >= 0.f && D >= 0.f)
		{
			AddPoint(P, Len);
		}
		else if (PrevD >= 0.f || D >= 0.f)
		{
			// the segment crosses the plane: add the crossing (and the point itself if it is the visible end)
			const float T = PrevD / (PrevD - D);
			AddPoint(FMath::Lerp(PrevP, P, T), FMath::Lerp(PrevLen, Len, T));
			if (D >= 0.f)
			{
				AddPoint(P, Len);
			}
			else
			{
				Flush();
			}
		}
		PrevP = P;
		PrevD = D;
		PrevLen = Len;
	}
	Flush();

	// where the path ends: a small cross lying on the surface - green where the cat lands, red where it hits a wall
	if (J->GetTrajectoryEnd() != ECatJumpPathEnd::None && Depth(Path.Last()) > 8.f)
	{
		const FVector N = J->GetTrajectoryEndNormal().GetSafeNormal();
		const FVector T1 = FVector::CrossProduct(N, FMath::Abs(N.X) < 0.9f ? FVector::ForwardVector : FVector::RightVector).GetSafeNormal();
		const FVector T2 = FVector::CrossProduct(N, T1);
		const FVector P0 = Path.Last() + N * 0.5f;
		const FLinearColor Mark = J->GetTrajectoryEnd() == ECatJumpPathEnd::Landing ? FLinearColor(0.35f, 1.f, 0.5f) : FLinearColor(1.f, 0.35f, 0.25f);
		for (const FVector& Arm : { T1, T2 })
		{
			FVector2D A, B;
			if (UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(PC, P0 - Arm * 7.f, A, true)
				&& UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(PC, P0 + Arm * 7.f, B, true))
			{
				TArray<FVector2f> Seg = { FVector2f((float)A.X, (float)A.Y), FVector2f((float)B.X, (float)B.Y) };
				FSlateDrawElement::MakeLines(Out, Layer, PG, Seg, ESlateDrawEffect::None, FLinearColor(0.f, 0.f, 0.f, 0.45f), true, 5.f);
				FSlateDrawElement::MakeLines(Out, Layer, PG, Seg, ESlateDrawEffect::None, Mark, true, 2.5f);
			}
		}
	}
	return true;
}

FText UCatHUDWidget::ModeText() const
{
	const UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this);
	if (!G)
	{
		return FText::GetEmpty();
	}
	// frames of the last second and its longest frame (stutter shows there even when the frame count looks fine)
	return FText::FromString(FString::Printf(TEXT("%s   %.0f fps   worst frame %.0f ms"), *G->GetModeLabel(), G->GetFps(), G->GetWorstFrameMs()));
}

FText UCatHUDWidget::ToastText() const
{
	const double Now = GetWorld() ? GetWorld()->GetRealTimeSeconds() : 0.0;
	FString S;
	for (const FToast& T : Toasts)
	{
		if (T.Expire > Now)
		{
			S += T.Text.ToString() + TEXT("\n");
		}
	}
	return FText::FromString(S.TrimEnd());
}

EVisibility UCatHUDWidget::InGameVisibility() const
{
	const UCatSelectionSubsystem* S = UCatSelectionSubsystem::Get(this);
	const UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(this);
	if ((S && S->IsActive()) || (G && G->IsPhotoMode()) || UCatDemoSubsystem::IsDemoActive(this))
	{
		return EVisibility::Collapsed;
	}
	return EVisibility::SelfHitTestInvisible;
}

EVisibility UCatHUDWidget::FightVisibility() const
{
	const ACatPlayerController* PC = CatPC();
	const ACatCharacter* C = PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
	return C && C->CombatComp && C->CombatComp->IsInFight() && C->CombatComp->GetOpponent() ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed;
}

TOptional<float> UCatHUDWidget::Composure(bool bOpponent) const
{
	const ACatPlayerController* PC = CatPC();
	const ACatCharacter* C = PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
	if (C && bOpponent && C->CombatComp)
	{
		C = C->CombatComp->GetOpponent();
	}
	return C && C->CombatComp ? C->CombatComp->GetComposureFraction() : 0.f;
}

FText UCatHUDWidget::FightText(bool bOpponent) const
{
	const ACatPlayerController* PC = CatPC();
	const ACatCharacter* C = PC ? Cast<ACatCharacter>(PC->GetPawn()) : nullptr;
	if (C && bOpponent && C->CombatComp)
	{
		C = C->CombatComp->GetOpponent();
	}
	return C ? FText::FromString(CatClips::CatDisplayName(C->CatId)) : FText::GetEmpty();
}

FText UCatHUDWidget::TagText() const
{
	const UCatEventSubsystem* Ev = UCatEventSubsystem::Get(this);
	if (!Ev || !Ev->IsTagActive() || !Ev->GetTagIt())
	{
		return FText::GetEmpty();
	}
	const ACatPlayerController* PC = CatPC();
	const bool bMe = PC && PC->GetPawn() == Ev->GetTagIt();
	return FText::FromString(FString::Printf(TEXT("ZOOMIES TAG - %s %s it!  %.0fs"), bMe ? TEXT("You") : CatClips::CatDisplayName(Ev->GetTagIt()->CatId), bMe ? TEXT("are") : TEXT("is"), Ev->GetTagTimeLeft()));
}

TSharedRef<SWidget> UCatHUDWidget::RebuildWidget()
{
	TWeakObjectPtr<UCatHUDWidget> Self(this);
	auto Small = FCoreStyle::GetDefaultFontStyle("Regular", 11);
	auto Bold = FCoreStyle::GetDefaultFontStyle("Bold", 13);
	const FText Legend = LOCTEXT("Legend",
		"WASD  move (camera-relative)      Shift  gallop\n"
		"Mouse / arrows  look      Space  hold to charge a jump, release to leap (look up = higher; crouched = pounce)\n"
		"C  crouch-stalk      LMB  paw swipe (doors, eggs, cats, props)\n"
		"E  sniff > head-bonk > cuddle  (at speed: tag)\n"
		"V  dance party      P  photo mode (path tracer, 256 spp)\n"
		"F1  hide legend      Esc  menu\n"
		"Fights: LMB combo, Shift+LMB or C+Space pounce, A/D/S+Space dodge");

	auto MenuButton = [Self](const TAttribute<FText>& Label, TFunction<void(ACatPlayerController*)> Action)
	{
		return SNew(SBox).WidthOverride(320.f).Padding(FMargin(0, 5))
			[
				SNew(SButton)
				.HAlign(HAlign_Center)
				.OnClicked_Lambda([Self, Action]()
				{
					if (Self.IsValid())
					{
						if (ACatPlayerController* PC = Self->CatPC())
						{
							Action(PC);
						}
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock).Text(Label).Font(FCoreStyle::GetDefaultFontStyle("Bold", 16))
				]
			];
	};

	return SNew(SOverlay)
		// render-mode tag
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(14, 10)
		[
			SNew(STextBlock)
			.Text_Lambda([Self]() { return Self.IsValid() ? Self->ModeText() : FText::GetEmpty(); })
			.Font(Small)
			.ShadowOffset(FVector2D(1, 1))
			.ColorAndOpacity(FSlateColor(FLinearColor(1, 1, 1, 0.8f)))
			.Visibility_Lambda([Self]()
			{
				const UCatGraphicsSubsystem* G = Self.IsValid() ? UCatGraphicsSubsystem::Get(Self.Get()) : nullptr;
				return G && G->IsPhotoMode() ? EVisibility::Collapsed : EVisibility::SelfHitTestInvisible;
			})
		]
		// toasts
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0, 120, 0, 0)
		[
			SNew(STextBlock)
			.Text_Lambda([Self]() { return Self.IsValid() ? Self->ToastText() : FText::GetEmpty(); })
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 18))
			.Justification(ETextJustify::Center)
			.ShadowOffset(FVector2D(1.5f, 1.5f))
			.ColorAndOpacity(FSlateColor(FLinearColor(1.f, 0.92f, 0.75f)))
			.Visibility_Lambda([Self]() { return Self.IsValid() ? Self->InGameVisibility() : EVisibility::Collapsed; })
		]
		// tag timer
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0, 70, 0, 0)
		[
			SNew(STextBlock)
			.Text_Lambda([Self]() { return Self.IsValid() ? Self->TagText() : FText::GetEmpty(); })
			.Font(Bold)
			.ShadowOffset(FVector2D(1, 1))
			.ColorAndOpacity(FSlateColor(FLinearColor(0.6f, 1.f, 0.7f)))
		]
		// composure bars (contextual)
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0, 0, 0, 70)
		[
			SNew(SHorizontalBox)
			.Visibility_Lambda([Self]() { return Self.IsValid() ? Self->FightVisibility() : EVisibility::Collapsed; })
			+ SHorizontalBox::Slot().AutoWidth().Padding(12, 0)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Font(Bold).Text_Lambda([Self]() { return Self.IsValid() ? Self->FightText(false) : FText::GetEmpty(); })
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBox).WidthOverride(240.f).HeightOverride(10.f)
					[
						SNew(SProgressBar)
						.FillColorAndOpacity(FLinearColor(0.35f, 0.85f, 1.f))
						.Percent_Lambda([Self]() { return Self.IsValid() ? Self->Composure(false) : TOptional<float>(); })
					]
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(12, 0)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
				[
					SNew(STextBlock).Font(Bold).Text_Lambda([Self]() { return Self.IsValid() ? Self->FightText(true) : FText::GetEmpty(); })
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBox).WidthOverride(240.f).HeightOverride(10.f)
					[
						SNew(SProgressBar)
						.BarFillType(EProgressBarFillType::RightToLeft)
						.FillColorAndOpacity(FLinearColor(1.f, 0.45f, 0.3f))
						.Percent_Lambda([Self]() { return Self.IsValid() ? Self->Composure(true) : TOptional<float>(); })
					]
				]
			]
		]
		// legend
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(14, 14)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0, 0, 0, 0.35f))
			.Padding(FMargin(10, 6))
			.Visibility_Lambda([Self]()
			{
				return Self.IsValid() && Self->bLegend && Self->InGameVisibility() != EVisibility::Collapsed ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed;
			})
			[
				SNew(STextBlock).Text(Legend).Font(Small).ColorAndOpacity(FSlateColor(FLinearColor(1, 1, 1, 0.9f)))
			]
		]
		// photo mode hint
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(14, 14)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("Photo", "PHOTO MODE  -  accumulating 256 spp  -  P to exit"))
			.Font(Small)
			.ShadowOffset(FVector2D(1, 1))
			.Visibility_Lambda([Self]()
			{
				const UCatGraphicsSubsystem* G = Self.IsValid() ? UCatGraphicsSubsystem::Get(Self.Get()) : nullptr;
				return G && G->IsPhotoMode() ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed;
			})
		]
		// pause menu
		+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Fill)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0, 0, 0, 0.55f))
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			.Visibility_Lambda([Self]() { return Self.IsValid() && Self->bPauseMenu ? EVisibility::Visible : EVisibility::Collapsed; })
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0, 0, 0, 18)
				[
					SNew(STextBlock).Text(LOCTEXT("Paused", "PAUSED")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 30))
				]
				+ SVerticalBox::Slot().AutoHeight()[MenuButton(LOCTEXT("Resume", "Resume"), [](ACatPlayerController* PC) { PC->TogglePauseMenu(); })]
				+ SVerticalBox::Slot().AutoHeight()[MenuButton(LOCTEXT("Switch", "Switch Cat"), [](ACatPlayerController* PC) { PC->SwitchCat(); })]
				// Auto -> High -> Medium -> Low -> Auto; applies at once (the lighting re-settles over a few seconds)
				+ SVerticalBox::Slot().AutoHeight()[MenuButton(TAttribute<FText>::CreateLambda([Self]()
					{
						const UCatGraphicsSubsystem* G = Self.IsValid() ? UCatGraphicsSubsystem::Get(Self.Get()) : nullptr;
						return G ? FText::FromString(G->GetQualitySettingLabel()) : FText::GetEmpty();
					}), [](ACatPlayerController* PC)
					{
						if (UCatGraphicsSubsystem* G = UCatGraphicsSubsystem::Get(PC)) G->CycleQualitySetting();
					})]
				+ SVerticalBox::Slot().AutoHeight()[MenuButton(LOCTEXT("Quit", "Quit"), [](ACatPlayerController* PC) { PC->ConsoleCommand(TEXT("quit")); })]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0, 14, 0, 0)
				[
					SNew(STextBlock)
					.Font(Small)
					.Text_Lambda([Self]() { return Self.IsValid() ? Self->ModeText() : FText::GetEmpty(); })
				]
			]
		];
}

#undef LOCTEXT_NAMESPACE
