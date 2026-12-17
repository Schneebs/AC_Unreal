#include "ACERetailChat.h"

namespace
{
// TextTag_IIDString accepts an unsigned IID followed by a nonempty string.
// Retail also serializes IIDs as 0x-prefixed hexadecimal.
bool ReadTellId(FStringView Id,uint32& Out)
{
    const bool Hex = Id.StartsWith(TEXT("0x"), ESearchCase::IgnoreCase);
    if (Hex) Id.RightChopInline(2);
    if (Id.IsEmpty()) return false;
    const uint32 Base = Hex ? 16u : 10u;
    uint32 Value = 0;
    for (const TCHAR C : Id)
    {
        if (!FChar::IsHexDigit(C)) return false;
        const uint32 Digit = FParse::HexDigit(C);
        if (Digit >= Base || Value > (MAX_uint32 - Digit) / Base) return false;
        Value = Value * Base + Digit;
    }
    Out=Value;
    return true;
}
}

FString ACERetailChat::DisplayText(FString Text,TArray<FACETellLink>* Links)
{
    if(Links)Links->Reset();
    constexpr FStringView Open = TEXTVIEW("<Tell:IIDString:");
    constexpr FStringView Close = TEXTVIEW("<\\Tell>");
    constexpr FStringView MagToolsClose = TEXTVIEW("<\\\\Tell>");
    int32 At = 0;
    if (!Text.FindChar(TEXT('<'), At)) return Text;

    const FStringView Input(Text);
    FString Result;
    int32 CopiedThrough = 0, OpenAt = INDEX_NONE, LabelAt = 0;
    int32 PayloadAt=0;
    uint32 Id=0;
    while (At < Input.Len())
    {
        const FStringView Tail = Input.RightChop(At);
        if (Tail.StartsWith(Open, ESearchCase::IgnoreCase))
        {
            OpenAt = INDEX_NONE;
            const int32 HeaderAt = At + Open.Len();
            At = HeaderAt;
            while (At < Input.Len() && Input[At] != TEXT('>') && Input[At] != TEXT('<')) ++At;
            if (At == Input.Len()) break;
            if (Input[At] == TEXT('<')) continue;
            const FStringView Header = Input.Mid(HeaderAt, At - HeaderAt);
            int32 Colon;
            if (Header.FindChar(TEXT(':'), Colon) && Colon + 1 < Header.Len() && ReadTellId(Header.Left(Colon),Id))
            {
                OpenAt = HeaderAt - Open.Len();
                PayloadAt = HeaderAt + Colon + 1;
                LabelAt = At + 1;
            }
        }
        else if (OpenAt != INDEX_NONE)
        {
            int32 EndLength = 0;
            if (Tail.StartsWith(Close, ESearchCase::IgnoreCase)) EndLength = Close.Len();
            else if (Tail.StartsWith(MagToolsClose, ESearchCase::IgnoreCase)) EndLength = MagToolsClose.Len();
            if (EndLength)
            {
                if (CopiedThrough == 0) Result.Reserve(Text.Len());
                Result.AppendChars(*Text + CopiedThrough, OpenAt - CopiedThrough);
                if(Links && At>LabelAt)
                    Links->Add({FIntPoint(Result.Len(),Result.Len()+At-LabelAt),static_cast<int32>(Id),Text.Mid(PayloadAt,LabelAt-1-PayloadAt)});
                Result.AppendChars(*Text + LabelAt, At - LabelAt);
                CopiedThrough = At + EndLength;
                At = CopiedThrough - 1;
                OpenAt = INDEX_NONE;
            }
        }
        ++At;
        while (At < Input.Len() && Input[At] != TEXT('<')) ++At;
    }
    if (!CopiedThrough) return Text;
    Result.AppendChars(*Text + CopiedThrough, Text.Len() - CopiedThrough);
    return Result;
}
