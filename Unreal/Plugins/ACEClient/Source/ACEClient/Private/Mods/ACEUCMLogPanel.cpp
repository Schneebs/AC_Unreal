#include "Mods/ACEPluginStyle.h"
#include "Mods/ACEPluginSubsystem.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SListView.h"
#include "Styling/CoreStyle.h"

namespace
{
    FLinearColor Color(EACEUCMLogLevel Level)
    {return Level==EACEUCMLogLevel::Error?FLinearColor(1,.35f,.3f):Level==EACEUCMLogLevel::Warning?FLinearColor(1,.73f,.28f):FLinearColor(.78f,.86f,.92f);}
    class SACEUCMLogPanel : public SCompoundWidget
    {
    public:
        SLATE_BEGIN_ARGS(SACEUCMLogPanel) {} SLATE_ARGUMENT(UACEPluginSubsystem*,Host) SLATE_END_ARGS()
        void Construct(const FArguments& Args)
        {
            Host=Args._Host;FACEPluginStyle::Use(Args._Host,TEXT("ucm.log"));
            auto Controls=SNew(SHorizontalBox);
            Controls->AddSlot().AutoWidth().Padding(0,0,12,0)[SNew(SCheckBox).Style(&FACEPluginStyle::Current()->Check)
                .IsChecked_Lambda([this]{return ProblemsOnly?ECheckBoxState::Checked:ECheckBoxState::Unchecked;})
                .OnCheckStateChanged_Lambda([this](ECheckBoxState V){ProblemsOnly=V==ECheckBoxState::Checked;Refresh();})
                [SNew(SACEPluginText).Text(FText::FromString(TEXT("Problems only")))]];
            Controls->AddSlot().AutoWidth()[SNew(SCheckBox).Style(&FACEPluginStyle::Current()->Check)
                .IsChecked_Lambda([this]{return Follow?ECheckBoxState::Checked:ECheckBoxState::Unchecked;})
                .OnCheckStateChanged_Lambda([this](ECheckBoxState V){Follow=V==ECheckBoxState::Checked;if(Follow){FollowLayoutPasses=3;List->ScrollToBottom();}})
                [SNew(SACEPluginText).Text(FText::FromString(TEXT("Follow latest")))]];
            Controls->AddSlot().FillWidth(1).HAlign(HAlign_Right)[SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::ButtonPadding)).ButtonStyle(&FACEPluginStyle::Current()->Button).IsFocusable(false)
                .Text(FText::FromString(TEXT("Copy log"))).OnClicked_Lambda([this]
                {
                    FString Text;for(const auto& E:Rows){Text+=E->ToText();Text+=TEXT("\r\n\r\n");}
                    FPlatformApplicationMisc::ClipboardCopy(*Text);return FReply::Handled();
                })];
            Controls->AddSlot().AutoWidth().Padding(6,0,0,0)[SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::ButtonPadding)).ButtonStyle(&FACEPluginStyle::Current()->Button).IsFocusable(false)
                .Text(FText::FromString(TEXT("Clear history"))).OnClicked_Lambda([this]{ConfirmClear=true;return FReply::Handled();})];
            ChildSlot[SNew(SBorder).Padding(12).BorderImage(&FACEPluginStyle::Current()->Background)
                [SNew(SVerticalBox)
                +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,8)[Controls]
                +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,8)
                [SNew(SHorizontalBox).Visibility_Lambda([this]{return ConfirmClear?EVisibility::Visible:EVisibility::Collapsed;})
                    +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
                    [SNew(SACEPluginText).AutoWrapText(true).Text(FText::FromString(TEXT("Clear all UCM history, including recent and saved entries?")))]
                    +SHorizontalBox::Slot().AutoWidth().Padding(6,0)
                    [SNew(SACEPluginButton).ButtonStyle(&FACEPluginStyle::Current()->Button).Text(FText::FromString(TEXT("Cancel")))
                        .OnClicked_Lambda([this]{ConfirmClear=false;return FReply::Handled();})]
                    +SHorizontalBox::Slot().AutoWidth()
                    [SNew(SACEPluginButton).ButtonStyle(&FACEPluginStyle::Current()->Button).Text(FText::FromString(TEXT("Clear all")))
                        .OnClicked_Lambda([this]{ConfirmClear=false;if(Host.IsValid())Host->ClearUCMLog();Refresh();return FReply::Handled();})]]
                +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,8)[SNew(SHorizontalBox)
                    +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SCheckBox).Style(&FACEPluginStyle::Current()->Check)
                    .ToolTipText(FText::FromString(TEXT("Save UCM history to disk. When off, new warnings and errors stay in memory for this session.")))
                    .IsChecked_Lambda([this]{return Host.IsValid() && !Host->IsUCMLoggingReduced() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;})
                    .OnCheckStateChanged_Lambda([this](ECheckBoxState Value){if (Host.IsValid()) Host->SetUCMLoggingReduced(Value != ECheckBoxState::Checked);})
                    [SNew(SACEPluginText).Text(FText::FromString(TEXT("Save UCM log")))]]
                    +SHorizontalBox::Slot().FillWidth(1).HAlign(HAlign_Right)
                    [SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::ButtonPadding)).ButtonStyle(&FACEPluginStyle::Current()->Button).IsFocusable(false)
                    .Text(FText::FromString(TEXT("Reset cleanup choice")))
                    .ToolTipText(FText::FromString(TEXT("Forget your saved answer and ask before cleaning old logs.")))
                    .IsEnabled_Lambda([this]{return Host.IsValid() && !Host->bCleaningLogFiles;})
                    .OnClicked_Lambda([this]{if (Host.IsValid()) Host->ResetLogCleanupChoice(); return FReply::Handled();})]
                    +SHorizontalBox::Slot().AutoWidth().Padding(6,0,0,0)
                    [SNew(SACEPluginButton).ContentPadding(FMargin(FACEPluginStyle::ButtonPadding)).ButtonStyle(&FACEPluginStyle::Current()->Button).IsFocusable(false)
                    .Text(FText::FromString(TEXT("Review old logs")))
                    .ToolTipText(FText::FromString(TEXT("Ask before deleting AC:Unreal and UCM log files at least two days old.")))
                    .IsEnabled_Lambda([this]{return Host.IsValid() && !Host->bCleaningLogFiles;})
                    .OnClicked_Lambda([this]{if (Host.IsValid()) Host->CleanLogFiles(); return FReply::Handled();})]]
                +SVerticalBox::Slot().AutoHeight()
                    [SNew(SACEPluginText).AutoWrapText(true)
                    .Visibility_Lambda([this]{return Host.IsValid() && !Host->LogCleanupStatus.IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed;})
                    .Text_Lambda([this]{return Host.IsValid() ? FText::FromString(Host->LogCleanupStatus) : FText::GetEmpty();})]
                +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,8)[SNew(SACEPluginText).AutoWrapText(true)
                    .ColorAndOpacity(Color(EACEUCMLogLevel::Warning)).Text_Lambda([this]
                    {
                        if(!Host.IsValid())return FText::GetEmpty();const auto E=Host->GetUCMLog().GetLastProblem();
                        return FText::FromString(E?TEXT("Latest problem: ")+E->ToText():TEXT("No problems recorded."));
                    })]
                +SVerticalBox::Slot().FillHeight(1)[SAssignNew(List,SListView<TSharedPtr<FACEUCMLogEntry>>)
                    .ListItemsSource(&Rows).SelectionMode(ESelectionMode::None)
                    .OnGenerateRow_Lambda([](TSharedPtr<FACEUCMLogEntry> E,const TSharedRef<STableViewBase>& Owner)
                    {
                        return SNew(STableRow<TSharedPtr<FACEUCMLogEntry>>,Owner).Padding(FMargin(3,7))
                            [SNew(SACEPluginText).AutoWrapText(true).Font(FACEPluginStyle::NativeFont("Regular",12))
                            .ColorAndOpacity(Color(E->Level)).Text_Lambda([E]{return FText::FromString(E->ToText());})];
                    })]
                +SVerticalBox::Slot().AutoHeight().Padding(0,8,0,0)[SNew(SACEPluginText).AutoWrapText(true)
                    .Font(FACEPluginStyle::NativeFont("Regular",11)).ColorAndOpacity(FLinearColor(.55f,.65f,.72f))
                    .Text_Lambda([this]
                    {
                        if(!Host.IsValid())return FText::GetEmpty();
                        return FText::FromString(FString::Printf(TEXT("%d / %d events · Oldest entries expire first.%s"),
                            Host->GetUCMLog().GetEntries().Num(),FACEUCMLog::Capacity,
                            Host->UCMLogSaveError.IsEmpty()?TEXT(""):*(TEXT("\n")+Host->UCMLogSaveError)));
                    })]]];
            Refresh();
        }
        virtual void Tick(const FGeometry& G,double Time,float Delta) override
        {
            SCompoundWidget::Tick(G,Time,Delta);
            if(Host.IsValid()&&SeenRevision!=Host->GetUCMLog().Revision)
            {
                // Slate reports the remaining fraction, not a pixel distance.
                if(FollowLayoutPasses==0&&!Rows.IsEmpty()&&List->GetScrollDistanceRemaining().Y>.001)Follow=false;
                Refresh();
            }
            // Wrapped rows acquire their actual height after the first Slate
            // layout. Reapply the end offset while that layout settles.
            if(Follow&&FollowLayoutPasses>0){List->ScrollToBottom();--FollowLayoutPasses;}
        }
    private:
        TWeakObjectPtr<UACEPluginSubsystem> Host;
        TArray<TSharedPtr<FACEUCMLogEntry>> Rows;
        TSharedPtr<SListView<TSharedPtr<FACEUCMLogEntry>>> List;
        uint64 SeenRevision=MAX_uint64;
        bool ProblemsOnly=false,Follow=true,ConfirmClear=false;
        int32 FollowLayoutPasses=0;
        void Refresh()
        {
            Rows.Reset();if(Host.IsValid())
            {
                for(const auto& E:Host->GetUCMLog().GetEntries())if(!ProblemsOnly||E->Level!=EACEUCMLogLevel::Info)Rows.Add(E);
                SeenRevision=Host->GetUCMLog().Revision;
            }
            if(List){List->RequestListRefresh();if(Follow){FollowLayoutPasses=3;List->ScrollToBottom();}}
        }
    };
}
TSharedRef<SWidget> UACEPluginSubsystem::MakeUCMLogPanel() { return SNew(SACEUCMLogPanel).Host(this); }
