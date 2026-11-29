#pragma once
#include "CoreMinimal.h"
class UACEClientSubsystem;
struct FACEWorldObject;
namespace ACEEquipmentLocation { int64 Resolve(const UACEClientSubsystem* Client,const FACEWorldObject& Obj,int64 PreferredSlotMask); }
