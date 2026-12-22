#include "Dat/ACEDatDatabase.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "Misc/Crc.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

namespace
{
	void CloseDatabaseUnlocked(TUniquePtr<IFileHandle>& KeptHandle, TMap<uint32, FACEDatFileEntry>& Files,
		bool& bOpen, uint32& BlockSize, uint32& BTreeRoot, uint32& DatFileSize, FString& FilePath)
	{
		KeptHandle.Reset();
		Files.Reset();
		bOpen = false;
		BlockSize = 0;
		BTreeRoot = 0;
		DatFileSize = 0;
		FilePath.Reset();
	}
}

bool FACEDatDatabase::Open(const FString& InFilePath)
{
	FScopeLock Lock(&IoMutex);
	CloseDatabaseUnlocked(KeptHandle, Files, bOpen, BlockSize, BTreeRoot, DatFileSize, FilePath);

	FilePath = InFilePath;
	IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
	if (!PlatformFile.FileExists(*FilePath))
	{
		UE_LOG(LogTemp, Error, TEXT("ACEDat: file not found: %s"), *FilePath);
		return false;
	}

	// Retail holds DAT handles with write access. Our read-only handle must permit
	// that sharing, otherwise running the two clients together prevents all asset loads.
	TUniquePtr<IFileHandle> Handle;
	// Short retries only — long Sleep() on the game thread looked like a hard hang (low CPU).
	// Background load can afford a few brief waits; callers also retry via EnsureLoaded.
	constexpr int32 MaxOpenAttempts = 4;
	for (int32 Attempt = 0; Attempt < MaxOpenAttempts; ++Attempt)
	{
		Handle = TUniquePtr<IFileHandle>(PlatformFile.OpenRead(*FilePath, /*bAllowWrite*/ true));
		if (Handle)
		{
			break;
		}
		if (Attempt + 1 < MaxOpenAttempts)
		{
			FPlatformProcess::Sleep(0.05f);
		}
	}
	if (!Handle)
	{
		UE_LOG(LogTemp, Error, TEXT("ACEDat: failed to open (locked/AV-scanned?) after %d attempts: %s"), MaxOpenAttempts, *FilePath);
		return false;
	}

	if (!ReadHeader(Handle.Get()))
	{
		return false;
	}

	TSet<uint32> VisitedDirectories;
	if (!ReadDirectoryTree(Handle.Get(), BTreeRoot, VisitedDirectories))
	{
		Files.Reset(); // A failed index must not expose partially discovered resources.
		UE_LOG(LogTemp, Error, TEXT("ACEDat: failed to index B-tree in %s"), *FilePath);
		return false;
	}

	// Record the embedded DAT version, not the client build or filename. This
	// lets reports distinguish old/custom data without rejecting server variants.
	uint32 Iteration = 0;
	if (const auto* Version = Files.Find(0xFFFF0001u); Version && Version->FileSize >= sizeof(uint32) && Version->FileSize <= (1u << 20))
	{
		TArray<uint8> Bytes;
		if (ReadSectorChain(Handle.Get(), Version->FileOffset, Version->FileSize, Bytes))
			FMemory::Memcpy(&Iteration, Bytes.GetData(), sizeof(Iteration));
	}
	if (bKeepOpen)
	{
		KeptHandle = MoveTemp(Handle);
	}

	bOpen = true;
	UE_LOG(LogTemp, Log, TEXT("ACEDat: opened %s (%d files, blockSize=%u, iteration=%u)"), *FilePath, Files.Num(), BlockSize, Iteration);
	return true;
}

void FACEDatDatabase::Close()
{
	FScopeLock Lock(&IoMutex);
	CloseDatabaseUnlocked(KeptHandle, Files, bOpen, BlockSize, BTreeRoot, DatFileSize, FilePath);
}

uint64 FACEDatDatabase::GetSourceFingerprint() const
{
	FScopeLock Lock(&IoMutex);
	if (FilePath.IsEmpty())
	{
		return 0;
	}
	IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
	const FFileStatData Stat = PlatformFile.GetStatData(*FilePath);
	// Login and streaming can open the same DAT through different path spellings.
	// A different fingerprint here evicts every tile from the previous session.
	FString SourcePath = FPaths::ConvertRelativePathToFull(FilePath);
#if PLATFORM_WINDOWS
	// GetFilenameOnDisk corrects case but deliberately preserves 8.3 aliases.
	if (SourcePath.Contains(TEXT("~")))
	{
		FPaths::MakePlatformFilename(SourcePath);
		const DWORD Capacity = ::GetLongPathNameW(*SourcePath, nullptr, 0);
		if (Capacity > 0 && Capacity <= MAX_int32)
		{
			TArray<TCHAR> Expanded;
			Expanded.SetNumUninitialized(static_cast<int32>(Capacity));
			const DWORD Length = ::GetLongPathNameW(*SourcePath, Expanded.GetData(), Capacity);
			if (Length && Length < Capacity) SourcePath = Expanded.GetData();
		}
	}
	SourcePath = PlatformFile.GetFilenameOnDisk(*SourcePath);
#endif
	FPaths::NormalizeFilename(SourcePath);
	uint32 Hash = FCrc::StrCrc32(*SourcePath);
	Hash = HashCombine(Hash, GetTypeHash(Stat.FileSize));
	Hash = HashCombine(Hash, GetTypeHash(Stat.ModificationTime.ToUnixTimestamp()));
	Hash = HashCombine(Hash, DatFileSize);
	Hash = HashCombine(Hash, static_cast<uint32>(Files.Num()));
	return (static_cast<uint64>(Hash) << 32) ^ static_cast<uint64>(DatFileSize);
}

bool FACEDatDatabase::ReadHeader(IFileHandle* Handle)
{
	constexpr int64 HeaderSize = 16 * sizeof(uint32) + 16;
	if (!Handle || Handle->Size() < int64(HeaderOffset) + HeaderSize || !Handle->Seek(HeaderOffset))
	{
		return false;
	}

	uint32 FileType = 0;
	uint32 DataSet = 0;
	uint32 DataSubset = 0;
	uint32 FreeHead = 0, FreeTail = 0, FreeCount = 0;
	uint32 NewLRU = 0, OldLRU = 0, UseLRU = 0;
	uint32 MasterMapID = 0;
	uint32 EnginePackVersion = 0, GamePackVersion = 0;
	uint8 VersionMajor[16];
	uint32 VersionMinor = 0;

	auto ReadU32 = [Handle](uint32& Out) -> bool
	{
		return Handle->Read(reinterpret_cast<uint8*>(&Out), sizeof(uint32));
	};

	if (!ReadU32(FileType) || !ReadU32(BlockSize) || !ReadU32(DatFileSize) || !ReadU32(DataSet) || !ReadU32(DataSubset))
	{
		return false;
	}
	if (!ReadU32(FreeHead) || !ReadU32(FreeTail) || !ReadU32(FreeCount) || !ReadU32(BTreeRoot))
	{
		return false;
	}
	if (!ReadU32(NewLRU) || !ReadU32(OldLRU) || !ReadU32(UseLRU) || !ReadU32(MasterMapID))
	{
		return false;
	}
	if (!ReadU32(EnginePackVersion) || !ReadU32(GamePackVersion))
	{
		return false;
	}
	if (!Handle->Read(VersionMajor, 16) || !ReadU32(VersionMinor))
	{
		return false;
	}

	if (BlockSize == 0)
	{
		UE_LOG(LogTemp, Error, TEXT("ACEDat: invalid block size in %s"), *FilePath);
		return false;
	}

	return true;
}

bool FACEDatDatabase::ReadSectorChain(IFileHandle* Handle, uint32 Offset, uint32 Size, TArray<uint8>& OutBuffer) const
{
	OutBuffer.Reset();
	// Validate before converting an untrusted uint32 length to an array count.
	// An incomplete/corrupt installation must fail rather than allocate gigabytes.
	if (!Handle || Size > MAX_int32 || int64(Size) > Handle->Size()) return false;
	OutBuffer.SetNumUninitialized(static_cast<int32>(Size));
	if (Size == 0)
	{
		return true;
	}

	const int64 FileSize = Handle->Size();
	uint32 NextAddress = 0;
	// Packaged Windows' buffered reader asserts when seeking beyond EOF rather
	// than returning false. Validate every sector and read before calling it.
	auto SeekSector = [&](uint32 Address)
	{
		return int64(Address) + int64(sizeof(uint32)) <= FileSize && Handle->Seek(Address)
			&& Handle->Read(reinterpret_cast<uint8*>(&NextAddress), sizeof(uint32));
	};
	auto ReadBytes = [&](uint8* Destination, uint32 Count)
	{
		const int64 Position = Handle->Tell();
		return Position >= 0 && Position <= FileSize && int64(Count) <= FileSize - Position
			&& Handle->Read(Destination, Count);
	};
	if (!SeekSector(Offset))
	{
		return false;
	}

	int32 BufferOffset = 0;
	uint32 Remaining = Size;
	const uint32 Chunk = BlockSize > 4 ? (BlockSize - 4) : 0;
	if (Chunk == 0)
	{
		return false;
	}

	// Guard against corrupt next-pointers: Remaining is unsigned, so subtracting Chunk when
	// Remaining < Chunk would wrap to a huge value and spin forever (hard freeze on DAT open).
	constexpr int32 MaxSectors = 1 << 20;
	int32 SectorsRead = 0;
	while (Remaining > 0)
	{
		if (++SectorsRead > MaxSectors)
		{
			UE_LOG(LogTemp, Error, TEXT("ACEDat: sector chain exceeded %d sectors (corrupt?)"), MaxSectors);
			return false;
		}

		if (NextAddress == 0)
		{
			if (!ReadBytes(OutBuffer.GetData() + BufferOffset, Remaining))
			{
				return false;
			}
			Remaining = 0;
		}
		else
		{
			if (Remaining < Chunk)
			{
				UE_LOG(LogTemp, Error, TEXT("ACEDat: sector chain truncated (Remaining=%u Chunk=%u)"), Remaining, Chunk);
				return false;
			}
			if (!ReadBytes(OutBuffer.GetData() + BufferOffset, Chunk))
			{
				return false;
			}
			BufferOffset += static_cast<int32>(Chunk);
			if (!SeekSector(NextAddress))
			{
				return false;
			}
			Remaining -= Chunk;
		}
	}

	return true;
}

bool FACEDatDatabase::ReadDirectoryTree(IFileHandle* Handle, uint32 RootSectorOffset, TSet<uint32>& Visited, int32 Depth)
{
	// Directory pointers come from the user's DATs. Cycles previously recursed
	// until stack exhaustion on the startup worker; very deep damaged trees did
	// the same. A 32-bit-addressed B-tree cannot legitimately need this depth.
	if (Depth >= 64 || RootSectorOffset == 0 || Visited.Contains(RootSectorOffset))
	{
		UE_LOG(LogTemp, Error, TEXT("ACEDat: invalid directory graph at %08X (depth=%d) in %s"), RootSectorOffset, Depth, *FilePath);
		return false;
	}
	Visited.Add(RootSectorOffset);
	// DatDirectoryHeader.ObjectSize = (uint*0x3E) + uint + (DatFile*0x3D)
	constexpr int32 BranchCount = 0x3E;
	constexpr uint32 DatFileObjectSize = sizeof(uint32) * 6;
	constexpr uint32 DirectoryObjectSize = (sizeof(uint32) * BranchCount) + sizeof(uint32) + (DatFileObjectSize * 0x3D);

	TArray<uint8> HeaderBlob;
	if (!ReadSectorChain(Handle, RootSectorOffset, DirectoryObjectSize, HeaderBlob))
	{
		return false;
	}

	FACEDatCursor Cur(HeaderBlob);
	bool bOk = true;

	uint32 Branches[BranchCount];
	for (int32 i = 0; i < BranchCount; ++i)
	{
		Branches[i] = Cur.ReadU32(bOk);
	}
	const uint32 EntryCount = Cur.ReadU32(bOk);
	if (!bOk || EntryCount > 0x3D)
	{
		return false;
	}

	TArray<FACEDatFileEntry> LocalEntries;
	LocalEntries.Reserve(EntryCount);
	for (uint32 i = 0; i < EntryCount; ++i)
	{
		FACEDatFileEntry E;
		Cur.ReadU32(bOk); // BitFlags unused
		E.ObjectId = Cur.ReadU32(bOk);
		E.FileOffset = Cur.ReadU32(bOk);
		E.FileSize = Cur.ReadU32(bOk);
		E.Date = Cur.ReadU32(bOk);
		E.Iteration = Cur.ReadU32(bOk);
		if (!bOk)
		{
			return false;
		}
		LocalEntries.Add(E);
	}

	if (Branches[0] != 0)
	{
		for (uint32 i = 0; i < EntryCount + 1; ++i)
		{
			if (!ReadDirectoryTree(Handle, Branches[i], Visited, Depth + 1))
			{
				return false;
			}
		}
	}

	for (const FACEDatFileEntry& E : LocalEntries)
	{
		Files.Add(E.ObjectId, E);
	}

	return true;
}

TArray<uint32> FACEDatDatabase::GetFileIds(uint8 Type,int32 MaxFileSize) const
{
    FScopeLock Lock(&IoMutex);
    TArray<uint32> Result;
    for(const auto& Pair:Files)
        if((Pair.Key>>24)==Type&&(MaxFileSize<=0||Pair.Value.FileSize<=uint32(MaxFileSize)))Result.Add(Pair.Key);
    Result.Sort();return Result;
}

bool FACEDatDatabase::ReadFile(uint32 ObjectId, TArray<uint8>& OutBuffer) const
{
	FScopeLock Lock(&IoMutex);
	OutBuffer.Reset();
	const FACEDatFileEntry* Entry = Files.Find(ObjectId);
	if (!Entry)
	{
		return false;
	}


	IFileHandle* Handle = KeptHandle.Get();
	TUniquePtr<IFileHandle> TempHandle;
	if (!Handle)
	{
		IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
		TempHandle.Reset(PlatformFile.OpenRead(*FilePath, true));
		Handle = TempHandle.Get();
	}
	if (!Handle)
	{
		return false;
	}

	return ReadSectorChain(Handle, Entry->FileOffset, Entry->FileSize, OutBuffer);
}
