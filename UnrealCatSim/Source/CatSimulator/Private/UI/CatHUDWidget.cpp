#include "CatHUDWidget.h"
#include "CatPlayerController.h"
#include "CatCharacter.h"
#include "CatCombatComponent.h"
#include "CatEventSubsystem.h"
#include "CatGraphicsSubsystem.h"
#include "CatDemoSubsystem.h"
#include "CatSelectionSubsystem.h"
#include "Engine/World.h"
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
		"Mouse / arrows  look      Space  jump / perch / mantle\n"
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
