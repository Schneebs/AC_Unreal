#include "CoreMinimal.h"

#if PLATFORM_LINUX && UE_GAME && !UE_SERVER
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/ScopeExit.h"
#include "RHIStrings.h"
#include "RHIUtilities.h"
#include <vulkan/vulkan_core.h>
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace
{
int32 VulkanCVar(const TCHAR* Name, int32 Default)
{
    const IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name);
    return Variable ? Variable->GetInt() : Default;
}

int32 DevicePriority(VkPhysicalDeviceType Type)
{
    if (Type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) return 0;
    if (Type == VK_PHYSICAL_DEVICE_TYPE_CPU) return 2;
    return 1;
}

// Match Linux VulkanRHI's SelectPhysicalDevice, including explicit adapter and vendor
// overrides. Testing the first enumerated GPU gives incorrect results on hybrid laptops.
int32 SelectAdapter(const TArray<VkPhysicalDeviceProperties>& Devices)
{
    int32 Adapter = VulkanCVar(TEXT("r.GraphicsAdapter"), -1);
    FParse::Value(FCommandLine::Get(), TEXT("graphicsadapter="), Adapter);
    if (Adapter >= 0 || Adapter == -2)
    {
        return Devices.IsValidIndex(Adapter) ? Adapter : 0;
    }
    const EGpuVendorId PreferredVendor = RHIGetPreferredAdapterVendor();
    const auto Priority = [PreferredVendor, Adapter](const VkPhysicalDeviceProperties& Props)
    {
        const bool Preferred = PreferredVendor != EGpuVendorId::Unknown &&
            RHIConvertToGpuVendorId(Props.vendorID) == PreferredVendor;
        return (Preferred ? 0 : 3) + (Adapter == -1 ? DevicePriority(Props.deviceType) : 0);
    };
    int32 Best = 0;
    for (int32 Index = 1; Index < Devices.Num(); ++Index)
    {
        if (Priority(Devices[Index]) < Priority(Devices[Best]))
        {
            Best = Index;
        }
    }
    return Best;
}

bool SupportsDescriptorLayout(const VkPhysicalDeviceDescriptorBufferPropertiesEXT& Buffer,
    const VkPhysicalDeviceDescriptorHeapPropertiesEXT& Heap, uint64 ResourceCount, uint64 SamplerCount)
{
    if (Buffer.bufferlessPushDescriptors && Buffer.maxDescriptorBufferBindings >= 3 &&
        Buffer.maxResourceDescriptorBufferBindings >= 1 && Buffer.maxSamplerDescriptorBufferBindings >= 1)
    {
        return true;
    }
    const uint64 ResourceSize = FMath::Max(Heap.bufferDescriptorSize, Heap.imageDescriptorSize);
    return ResourceSize && Heap.samplerDescriptorSize &&
        Heap.maxResourceHeapSize >= Heap.minResourceHeapReservedRange + ResourceCount * ResourceSize &&
        Heap.maxSamplerHeapSize >= Heap.minSamplerHeapReservedRange + SamplerCount * Heap.samplerDescriptorSize;
}

bool SupportsDescriptorMemory(const VkPhysicalDeviceMemoryProperties& Memory, const VkPhysicalDeviceProperties& Props)
{
    constexpr VkMemoryPropertyFlags Host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const bool CanUseLocal = RHIConvertToGpuVendorId(Props.vendorID) == EGpuVendorId::Amd ||
        Props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    for (uint32 Index = 0; Index < Memory.memoryTypeCount; ++Index)
    {
        // FDeviceMemoryManager::SupportsMemoryType uses exact equality. A
        // host-cached superset (e.g. llvmpipe's sole type) does not qualify.
        const auto Flags = Memory.memoryTypes[Index].propertyFlags;
        if (Flags == Host || (CanUseLocal && Flags == (Host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))
        {
            return true;
        }
    }
    return false;
}

// UE 5.8's SM6 profile does not include VulkanRHI's additional bindless checks.
// Mirror VerifyDescriptorBufferSupport and VerifyDescriptorHeapSupport before any
// logical device, pipeline or renderer resource is created.
bool SupportsCookedBindless(VkInstance Instance, PFN_vkGetInstanceProcAddr GetProc,
    VkPhysicalDevice Device, const VkPhysicalDeviceProperties& Props)
{
    const auto Enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(GetProc(Instance, "vkEnumerateDeviceExtensionProperties"));
    const auto GetFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(GetProc(Instance, "vkGetPhysicalDeviceFeatures2"));
    const auto GetProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(GetProc(Instance, "vkGetPhysicalDeviceProperties2"));
    const auto GetMemory = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(GetProc(Instance, "vkGetPhysicalDeviceMemoryProperties"));
    if (!Enumerate || !GetFeatures || !GetProperties || !GetMemory || Props.limits.maxBoundDescriptorSets < 3) return false;

    uint32 Count = 0;
    if (Enumerate(Device, nullptr, &Count, nullptr) != VK_SUCCESS || Count == 0) return false;
    TArray<VkExtensionProperties> Extensions;
    Extensions.SetNumUninitialized(Count);
    if (Enumerate(Device, nullptr, &Count, Extensions.GetData()) != VK_SUCCESS) return false;
    Extensions.SetNum(Count);
    const auto Has = [&Extensions](const char* Name)
    {
        return Extensions.ContainsByPredicate([Name](const VkExtensionProperties& Ext)
        {
            return FCStringAnsi::Strcmp(Ext.extensionName, Name) == 0;
        });
    };
    // The UE Linux SM6 profile creates a Vulkan 1.3 instance. Maintenance5
    // therefore still has to be available as an extension.
    const bool CanUseHeap = Has(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME);
    const bool CanUseBuffer = Has(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME) &&
        Has(VK_EXT_MUTABLE_DESCRIPTOR_TYPE_EXTENSION_NAME) && VulkanCVar(TEXT("r.Vulkan.AllowSynchronization2"), 1) != 0;
    // VulkanRHI activates these feature structures from the device extension list,
    // including the extensions that have since been promoted to core.
    if (!Has(VK_KHR_MAINTENANCE_5_EXTENSION_NAME) || !Has(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME) ||
        !Has(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME) || (!CanUseHeap && !CanUseBuffer)) return false;

    VkPhysicalDeviceDescriptorHeapFeaturesEXT Heap{};
    Heap.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT;
    VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT Mutable{};
    Mutable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MUTABLE_DESCRIPTOR_TYPE_FEATURES_EXT;
    Mutable.pNext = CanUseHeap ? &Heap : nullptr;
    VkPhysicalDeviceDescriptorBufferFeaturesEXT Buffer{};
    Buffer.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT;
    Buffer.pNext = &Mutable;
    VkPhysicalDeviceMaintenance5FeaturesKHR Maintenance{};
    Maintenance.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR;
    Maintenance.pNext = CanUseBuffer ? static_cast<void*>(&Buffer) : static_cast<void*>(&Heap);
    VkPhysicalDeviceVulkan12Features Core12{};
    Core12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    Core12.pNext = &Maintenance;
    VkPhysicalDeviceFeatures2 Features{};
    Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    Features.pNext = &Core12;
    GetFeatures(Device, &Features);
    if (!Core12.bufferDeviceAddress || !Core12.runtimeDescriptorArray || !Core12.descriptorBindingPartiallyBound ||
        !Core12.descriptorBindingUpdateUnusedWhilePending || !Core12.descriptorBindingVariableDescriptorCount || !Maintenance.maintenance5)
        return false;

    VkPhysicalDeviceMemoryProperties Memory{};
    GetMemory(Device, &Memory);
    if (!SupportsDescriptorMemory(Memory, Props)) return false;

    VkPhysicalDeviceDescriptorHeapPropertiesEXT HeapProps{};
    HeapProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_PROPERTIES_EXT;
    VkPhysicalDeviceDescriptorBufferPropertiesEXT BufferProps{};
    BufferProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT;
    VkPhysicalDeviceProperties2 Properties{};
    Properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    if (Heap.descriptorHeap)
    {
        Properties.pNext = &HeapProps;
    }
    if (Buffer.descriptorBuffer && Mutable.mutableDescriptorType)
    {
        BufferProps.pNext = Properties.pNext;
        Properties.pNext = &BufferProps;
    }
    GetProperties(Device, &Properties);

    const uint64 ResourceCount = VulkanCVar(TEXT("r.Vulkan.Bindless.MaxResourceDescriptorCount"), 768 * 1024);
    const uint64 SamplerCount = VulkanCVar(TEXT("r.Vulkan.Bindless.MaxSamplerDescriptorCount"), 2048);
    return SupportsDescriptorLayout(BufferProps, HeapProps, ResourceCount, SamplerCount);
}
}

void ACESelectLinuxVulkanRenderer()
{
    const TCHAR* Cmd = FCommandLine::Get();
    for (const TCHAR* Override : { TEXT("sm5"), TEXT("sm6"), TEXT("nullrhi"), TEXT("opengl"),
        TEXT("es31"), TEXT("FeatureLevelES31"), TEXT("FeatureLevelES3_1") })
        if (FParse::Param(Cmd, Override)) return;

    // Leave reporting of a missing Vulkan loader/driver to the engine.
    void* Loader = FPlatformProcess::GetDllHandle(TEXT("libvulkan.so.1"));
    if (!Loader) return;
    ON_SCOPE_EXIT { FPlatformProcess::FreeDllHandle(Loader); };
    const auto GetProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(FPlatformProcess::GetDllExport(Loader, TEXT("vkGetInstanceProcAddr")));
    if (!GetProc) return;
    const auto Create = reinterpret_cast<PFN_vkCreateInstance>(GetProc(nullptr, "vkCreateInstance"));
    if (!Create) return;
    VkApplicationInfo App{};
    App.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    App.pApplicationName = "ACUnreal";
    const auto GetVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(GetProc(nullptr, "vkEnumerateInstanceVersion"));
    uint32 LoaderVersion = VK_API_VERSION_1_0;
    if (!GetVersion || GetVersion(&LoaderVersion) != VK_SUCCESS || LoaderVersion < VK_API_VERSION_1_1) return;
    App.apiVersion = FMath::Min(LoaderVersion, VK_API_VERSION_1_3);
    VkInstanceCreateInfo Info{};
    Info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    Info.pApplicationInfo = &App;
    VkInstance Instance = VK_NULL_HANDLE;
    if (Create(&Info, nullptr, &Instance) != VK_SUCCESS) return;
    const auto Destroy = reinterpret_cast<PFN_vkDestroyInstance>(GetProc(Instance, "vkDestroyInstance"));
    ON_SCOPE_EXIT { Destroy(Instance, nullptr); };
    const auto Enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(GetProc(Instance, "vkEnumeratePhysicalDevices"));
    const auto GetProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(GetProc(Instance, "vkGetPhysicalDeviceProperties"));
    uint32 Count = 0;
    if (Enumerate(Instance, &Count, nullptr) != VK_SUCCESS || Count == 0) return;
    TArray<VkPhysicalDevice> Devices;
    Devices.SetNumUninitialized(Count);
    if (Enumerate(Instance, &Count, Devices.GetData()) != VK_SUCCESS || Count == 0) return;
    TArray<VkPhysicalDeviceProperties> Props;
    Props.SetNumUninitialized(Count);
    for (uint32 Index = 0; Index < Count; ++Index) GetProperties(Devices[Index], &Props[Index]);
    const int32 Adapter = SelectAdapter(Props);
    if (Props[Adapter].deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
        FCommandLine::Append(TEXT(" -AllowCPUDevices"));

    // RHIInit has not initialized the data-driven shader platform table yet.
    FString Setting;
    ERHIBindlessConfiguration Bindless = ERHIBindlessConfiguration::Disabled;
    GConfig->GetString(TEXT("ShaderPlatformConfig VULKAN_SM6"), TEXT("BindlessConfiguration"), Setting, GEngineIni);
    GetBindlessConfigurationFromString(Setting, Bindless);
    if (Props[Adapter].apiVersion >= VK_API_VERSION_1_3 && Bindless > ERHIBindlessConfiguration::RayTracing &&
        !SupportsCookedBindless(Instance, GetProc, Devices[Adapter], Props[Adapter]))
    {
        UE_LOG(LogTemp, Display, TEXT("Linux Vulkan: selecting SM5 on %s (the SM6 cook requires bindless descriptors unsupported by this driver)."),
            UTF8_TO_TCHAR(Props[Adapter].deviceName));
        FCommandLine::Append(TEXT(" -sm5"));
    }
    // Otherwise leave the choice to VulkanRHI's full SM6 and SM5 profile checks.
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACELinuxVulkanBindlessTest, "ACE.Linux.Vulkan.BindlessEligibility",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACELinuxVulkanBindlessTest::RunTest(const FString&)
{
    VkPhysicalDeviceProperties GPU{};
    GPU.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    VkPhysicalDeviceMemoryProperties Memory{};
    Memory.memoryTypeCount = 1;
    auto& Flags = Memory.memoryTypes[0].propertyFlags;
    Flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    TestTrue(TEXT("Host-visible coherent memory"), SupportsDescriptorMemory(Memory, GPU));
    Flags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    TestFalse(TEXT("Cached superset rejected by VulkanRHI"), SupportsDescriptorMemory(Memory, GPU));
    Flags &= ~VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    GPU.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    TestTrue(TEXT("Integrated GPU local coherent memory"), SupportsDescriptorMemory(Memory, GPU));

    VkPhysicalDeviceDescriptorBufferPropertiesEXT Buffer{};
    VkPhysicalDeviceDescriptorHeapPropertiesEXT Heap{};
    Buffer.bufferlessPushDescriptors = true;
    Buffer.maxDescriptorBufferBindings = 3;
    Buffer.maxResourceDescriptorBufferBindings = Buffer.maxSamplerDescriptorBufferBindings = 1;
    TestTrue(TEXT("Descriptor buffers alone qualify"), SupportsDescriptorLayout(Buffer, Heap, 32, 8));
    Buffer.maxDescriptorBufferBindings = 2;
    TestFalse(TEXT("Too few buffer bindings"), SupportsDescriptorLayout(Buffer, Heap, 32, 8));
    Heap.bufferDescriptorSize = 16;
    Heap.imageDescriptorSize = 32;
    Heap.samplerDescriptorSize = 16;
    Heap.minResourceHeapReservedRange = Heap.minSamplerHeapReservedRange = 64;
    Heap.maxResourceHeapSize = 32 * 32 + 64;
    Heap.maxSamplerHeapSize = 8 * 16 + 64;
    TestTrue(TEXT("Descriptor heap alone qualifies"), SupportsDescriptorLayout(Buffer, Heap, 32, 8));
    --Heap.maxResourceHeapSize;
    TestFalse(TEXT("Heap must include reserved space"), SupportsDescriptorLayout(Buffer, Heap, 32, 8));
    return true;
}
#endif
#endif
