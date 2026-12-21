#include "Dat/ACEDiskTileCache.h"
#include "ACEAtomicFile.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeRWLock.h"
#include "Serialization/Archive.h"

namespace ACEDiskTileCache
{
	namespace
	{
		FString EnsureDir(const FString& Rel)
		{
			const FString Dir = GetRootDir() / Rel;
			IFileManager::Get().MakeDirectory(*Dir, true);
			return Dir;
		}

		bool FilenameHasFingerprint(const FString& Filename, uint64 Fingerprint)
		{
			const FString Needle = FString::Printf(TEXT("%016llX"), Fingerprint);
			return Filename.Contains(Needle, ESearchCase::IgnoreCase);
		}

		bool IsTemporaryTile(const FString& Name)
		{
			return Name.EndsWith(TEXT(".tmp"), ESearchCase::IgnoreCase)
				|| Name.Contains(TEXT(".tmp."), ESearchCase::IgnoreCase);
		}

		// Windows can deny a new read while a rename holds delete access.
		// Keep the locks bounded and allow concurrent reads and unrelated tiles.
		FRWLock& TileLock(const FString& Path)
		{
			static FRWLock Locks[256];
			return Locks[GetTypeHash(Path) % UE_ARRAY_COUNT(Locks)];
		}
	}

	FString GetRootDir()
	{
		return FPaths::ProjectSavedDir() / TEXT("ACEClient") / TEXT("MeshCache");
	}

	FString GetLandblocksDir() { return EnsureDir(TEXT("Landblocks")); }
	FString GetEnvCellsDir() { return EnsureDir(TEXT("EnvCells")); }
	FString GetPCodesDir() { return EnsureDir(TEXT("PCodes")); }
	FString GetSceneryDir() { return EnsureDir(TEXT("Scenery")); }

	bool ReadTile(const FString& Path, TArray<uint8>& Bytes, int32 MaxBytes)
	{
		Bytes.Reset();
		if (Path.IsEmpty()) return false;
		// A prior FileExists/FileSize lookup can race eviction or another build.
		FReadScopeLock Guard(TileLock(Path));
		TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
		if (!Reader) return false;
		const int64 Size = Reader->TotalSize();
		if (Size <= 0 || Size > MaxBytes) return false;
		Bytes.SetNumUninitialized(static_cast<int32>(Size));
		Reader->Serialize(Bytes.GetData(), Size);
		return Reader->Close() && !Reader->IsError();
	}

	bool WriteTile(const FString& Path, const TArray<uint8>& Bytes)
	{
		if (Path.IsEmpty() || Bytes.IsEmpty()) return false;
		// A foreground request and several streaming jobs can build the same
		// tile in one process. Each writer must own a different staging file.
		const FString Temp = Path + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
		if (FFileHelper::SaveArrayToFile(Bytes, *Temp))
		{
			FWriteScopeLock Guard(TileLock(Path));
			if (ACEAtomicFile::Replace(Path, Temp)) return true;
		}
		FPlatformFileManager::Get().GetPlatformFile().DeleteFile(*Temp);
		return false;
	}

	int32 PurgeStaleFingerprint(const FString& Dir, uint64 CurrentFingerprint)
	{
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Dir / TEXT("*")), true, false);
		int32 Removed = 0;
		int64 Freed = 0;
		// Other clients and our own async workers can be publishing tiles during login.
		const FDateTime ExpiredBefore = FDateTime::UtcNow() - FTimespan::FromHours(1);
		for (const FString& Name : Files)
		{
			const FString Path = Dir / Name;
			const bool bTmp = IsTemporaryTile(Name);
			if (bTmp)
			{
				const FDateTime Modified = IFileManager::Get().GetTimeStamp(*Path);
				if (Modified == FDateTime::MinValue() || Modified >= ExpiredBefore) continue;
			}
			const bool bStale = !bTmp && CurrentFingerprint != 0
				&& !FilenameHasFingerprint(Name, CurrentFingerprint);
			if (!bTmp && !bStale)
			{
				continue;
			}
			const int64 Sz = IFileManager::Get().FileSize(*Path);
			if (IFileManager::Get().Delete(*Path, false, true))
			{
				++Removed;
				if (Sz > 0)
				{
					Freed += Sz;
				}
			}
		}
		if (Removed > 0)
		{
			UE_LOG(LogTemp, Log,
				TEXT("ACEDiskTileCache: purged %d stale/tmp files from %s (freed %.1f MB, keep fp=%016llX)"),
				Removed, *Dir, Freed / (1024.0 * 1024.0), CurrentFingerprint);
		}
		return Removed;
	}

	int32 EnforceBudget(const FString& Dir, uint64 MaxBytes)
	{
		if (MaxBytes == 0)
		{
			return 0;
		}

		struct FEntry
		{
			FString Path;
			int64 Size = 0;
			FDateTime MTime;
		};
		TArray<FEntry> Entries;
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Dir / TEXT("*")), true, false);
		uint64 Total = 0;
		for (const FString& Name : Files)
		{
			if (IsTemporaryTile(Name))
			{
				continue;
			}
			FEntry E;
			E.Path = Dir / Name;
			E.Size = IFileManager::Get().FileSize(*E.Path);
			if (E.Size <= 0)
			{
				continue;
			}
			E.MTime = IFileManager::Get().GetTimeStamp(*E.Path);
			Total += static_cast<uint64>(E.Size);
			Entries.Add(MoveTemp(E));
		}
		if (Total <= MaxBytes)
		{
			return 0;
		}

		Entries.Sort([](const FEntry& A, const FEntry& B)
		{
			return A.MTime < B.MTime;
		});

		int32 Removed = 0;
		uint64 Freed = 0;
		for (const FEntry& E : Entries)
		{
			if (Total <= MaxBytes)
			{
				break;
			}
			if (IFileManager::Get().Delete(*E.Path, false, true))
			{
				Total -= static_cast<uint64>(E.Size);
				Freed += static_cast<uint64>(E.Size);
				++Removed;
			}
		}
		if (Removed > 0)
		{
			UE_LOG(LogTemp, Log,
				TEXT("ACEDiskTileCache: budget trim %s — removed %d files (%.1f MB), now ~%.1f MB (cap %.1f MB)"),
				*Dir, Removed, Freed / (1024.0 * 1024.0),
				Total / (1024.0 * 1024.0), MaxBytes / (1024.0 * 1024.0));
		}
		return Removed;
	}

	void Touch(const FString& Path)
	{
		if (Path.IsEmpty()) return;
		const FDateTime Now = FDateTime::UtcNow();
		const FDateTime Modified = IFileManager::Get().GetTimeStamp(*Path);
		if (Modified == FDateTime::MinValue() || Modified >= Now - FTimespan::FromMinutes(1)) return;
		FWriteScopeLock Guard(TileLock(Path));
		IFileManager::Get().SetTimeStamp(*Path, Now);
	}

	void MaintainAfterDatLoad(uint64 CurrentFingerprint)
	{
		PurgeStaleFingerprint(GetLandblocksDir(), CurrentFingerprint);
		PurgeStaleFingerprint(GetEnvCellsDir(), CurrentFingerprint);
		PurgeStaleFingerprint(GetPCodesDir(), CurrentFingerprint);
		PurgeStaleFingerprint(GetSceneryDir(), CurrentFingerprint);

		EnforceBudget(GetLandblocksDir(), LandblockBudgetBytes);
		EnforceBudget(GetEnvCellsDir(), EnvCellBudgetBytes);
		EnforceBudget(GetPCodesDir(), PCodeBudgetBytes);
		EnforceBudget(GetSceneryDir(), SceneryBudgetBytes);
	}
}
