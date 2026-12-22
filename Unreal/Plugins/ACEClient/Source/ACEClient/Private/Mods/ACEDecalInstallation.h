#pragma once

#include "CoreMinimal.h"

namespace ACEDecalInstallation
{
    struct FRegistration
    {
        FString Id, Name, Object, Assembly, DllPath;
        bool Enabled = true;
    };

    // Paths are local to a machine. Portable catalogs carry identities and filenames.
    TArray<FRegistration> Catalog(const FString& UserDirectory, FString& Error);
    bool ExportCatalog(const TArray<FRegistration>& Plugins, const FString& Destination);
    bool ImportCatalog(const FString& Text,const FString& Directory);

    struct FLocations
    {
        FString DecalDirectory, TankDll, ArrowDll, TankProfiles, ArrowAtlas;
    };

    // Read-only discovery when the settings page opens. No plugin is loaded.
    FLocations Detect();
}
