// Small, console-only preflight used by the Robot-UI installer.
// Exit codes:
//   0  at least one Vulkan device can create the graphics device Robot-UI needs
//   11 VkInstance creation failed (Vulkan loader/ICD problem)
//   12 no physical Vulkan device (usually missing/old GPU driver)
//   13 devices exist but none exposes a graphics queue + VK_KHR_swapchain
//
// Build (x64 Native Tools Command Prompt):
//   cl /nologo /std:c++17 /EHsc /MT /O2 /Fe:assets\VulkanProbe.exe VulkanProbe.cpp ^
//      /I"%VULKAN_SDK%\Include" /link /LIBPATH:"%VULKAN_SDK%\Lib" vulkan-1.lib

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstring>
#include <vector>

int wmain()
{
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Robot-UI installer preflight";
    app.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;

    VkInstance instance = VK_NULL_HANDLE;
    VkResult r = vkCreateInstance(&ici, nullptr, &instance);
    if (r != VK_SUCCESS || instance == VK_NULL_HANDLE)
    {
        wprintf(L"VK_INSTANCE_FAIL 0x%08X\n", (unsigned)r);
        return 11;
    }

    uint32_t count = 0;
    r = vkEnumeratePhysicalDevices(instance, &count, nullptr);
    if (r != VK_SUCCESS || count == 0)
    {
        wprintf(L"VK_NO_DEVICE\n");
        vkDestroyInstance(instance, nullptr);
        return 12;
    }

    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS)
    {
        vkDestroyInstance(instance, nullptr);
        return 12;
    }

    bool usable = false;
    for (VkPhysicalDevice device : devices)
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(device, &props);

        uint32_t queueCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, nullptr);
        std::vector<VkQueueFamilyProperties> queues(queueCount);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, queues.data());
        int graphicsFamily = -1;
        for (uint32_t qi = 0; qi < queueCount; ++qi)
        {
            if ((queues[qi].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0)
            {
                graphicsFamily = (int)qi;
                break;
            }
        }

        uint32_t extCount = 0;
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> extensions(extCount);
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, extensions.data());
        bool hasSwapchain = false;
        for (const VkExtensionProperties& ext : extensions)
            if (std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
                hasSwapchain = true;

        bool canCreateDevice = false;
        if (graphicsFamily >= 0 && hasSwapchain)
        {
            const float priority = 1.0f;
            VkDeviceQueueCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qci.queueFamilyIndex = (uint32_t)graphicsFamily;
            qci.queueCount = 1;
            qci.pQueuePriorities = &priority;
            const char* names[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
            VkDeviceCreateInfo dci{};
            dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            dci.queueCreateInfoCount = 1;
            dci.pQueueCreateInfos = &qci;
            dci.enabledExtensionCount = 1;
            dci.ppEnabledExtensionNames = names;
            VkDevice logical = VK_NULL_HANDLE;
            if (vkCreateDevice(device, &dci, nullptr, &logical) == VK_SUCCESS)
            {
                canCreateDevice = true;
                vkDestroyDevice(logical, nullptr);
            }
        }

        printf("DEVICE type=%u name=%s graphics=%d swapchain=%d create=%d\n",
            (unsigned)props.deviceType, props.deviceName,
            graphicsFamily >= 0 ? 1 : 0, hasSwapchain ? 1 : 0, canCreateDevice ? 1 : 0);
        if (canCreateDevice)
            usable = true;
    }

    vkDestroyInstance(instance, nullptr);
    return usable ? 0 : 13;
}
