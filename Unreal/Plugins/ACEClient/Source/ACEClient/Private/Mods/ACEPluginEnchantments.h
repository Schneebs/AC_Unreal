#pragma once
#include "ACEClientSubsystem.h"
#include "ACEDatSubsystem.h"
#include "Dom/JsonObject.h"

namespace ACEPluginEnchantments
{
inline TArray<TSharedPtr<FJsonValue>> Read(UACEClientSubsystem* Client,UACEDatSubsystem* Dat)
{
    const double Now=FPlatformTime::Seconds();
    TArray<TSharedPtr<FJsonValue>> Rows;
    for(const auto& Effect:Client->GetActiveEnchantments(true))
    {
        auto Row=MakeShared<FJsonObject>();
        Row->SetNumberField(TEXT("id"),Effect.SpellId);
        Row->SetBoolField(TEXT("cooldown"),Effect.bCooldown);
        Row->SetNumberField(TEXT("remaining"),Effect.Duration<0?-1.:FMath::Max(0.,Effect.Duration+Effect.StartTime-(Now-Effect.ReceivedAt)));
        FString Name;uint32 Icon=0;
        if(Dat && Dat->TryGetSpellInfo(Effect.SpellId,Name,Icon))Row->SetStringField(TEXT("name"),Name);
        if(Dat && !Effect.bCooldown)
        {
            uint32 Flags=0,TargetType=0,School=0,Level=0;
            if(Dat->TryGetSpellTargeting(Effect.SpellId,Flags,TargetType))
            {
                // ACE.Entity.Enum.SpellFlags.Beneficial in the client DAT.
                Row->SetBoolField(TEXT("beneficial"),(Flags & 0x4u)!=0);
            }
            if(Dat->TryGetSpellSchoolAndLevel(Effect.SpellId,School,Level))
                Row->SetNumberField(TEXT("school"),School);
        }
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    return Rows;
}
}
