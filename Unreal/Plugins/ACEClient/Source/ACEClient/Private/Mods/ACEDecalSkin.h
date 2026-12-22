#pragma once
#if PLATFORM_WINDOWS
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Engine/Texture2D.h"
#include "Widgets/SWidget.h"

class FACEPluginStyle;

// A saved VVS theme belongs to one view. Grayscale masks and DAT resources
// stay local to the installation. The host sends only bounded image pixels.
class FACEDecalSkin
{
public:
    explicit FACEDecalSkin(const FString& Wire);
    bool HasFill(const FString& Key) const;
    FLinearColor FillColor(const FString& Key,FLinearColor Default) const;
    int32 Number(const FString& Key,int32 Default) const;
    FString Text(const FString& Key,const FString& Default) const;
    FLinearColor Ink(const FString& Key,FLinearColor Default) const;
    TSharedRef<SWidget> Fill(const FString& Key,TSharedRef<FACEPluginStyle> Art,FLinearColor Default=FLinearColor::Transparent) const;
    FMargin Borders(bool Resizable) const;
    TSharedRef<SWidget> Frame(TSharedRef<SWidget> Content,TSharedRef<FACEPluginStyle> Art,bool Resizable,TAttribute<bool> HideChrome) const;
    FString Name;
private:
    TSharedPtr<FJsonObject> Values,Fills;
    TMap<FString,TStrongObjectPtr<UTexture2D>> Images;
};
#endif
