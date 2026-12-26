#include <vulkan/vulkan.h>

#define INSTANCE_FUNCTIONS F(vkEnumeratePhysicalDevices) F(vkCreateDevice) F(vkDestroyInstance)
#define DEVICE_FUNCTIONS F(vkGetDeviceQueue) F(vkCreateFence) F(vkQueueSubmit) F(vkWaitForFences) F(vkDestroyFence) \
                         F(vkDestroyDevice)

#define F(name) PFN_##name name;
struct instance { VkInstance host; INSTANCE_FUNCTIONS };
struct device { VkDevice host; DEVICE_FUNCTIONS };
#undef F

/* Opens the driver, as Wine does at its first need of Vulkan */
int win32u_open(const char *driver, int older_wine);
VkResult win32u_create_instance(struct instance *instance);
VkResult win32u_create_device(struct instance *instance, struct device *device);
