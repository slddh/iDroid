// SPDX-License-Identifier: GPL-3.0-or-later
// 小米平板 7 Ultra (XRing O1 / Mali-G925) 只读 Vulkan 与 dma_heap 能力探测工具
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/ioctl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

struct dma_heap_allocation_data {
    uint64_t len;
    uint32_t fd;
    uint32_t fd_flags;
    uint64_t heap_flags;
};
#define DMA_HEAP_IOC_MAGIC 'H'
#define DMA_HEAP_IOCTL_ALLOC _IOWR(DMA_HEAP_IOC_MAGIC, 0x0, struct dma_heap_allocation_data)

static void print_mem_flags(VkMemoryPropertyFlags f) {
    if (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) printf("DEVICE_LOCAL ");
    if (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) printf("HOST_VISIBLE ");
    if (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) printf("HOST_COHERENT ");
    if (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) printf("HOST_CACHED ");
    if (f & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) printf("LAZILY_ALLOCATED ");
    if (f & VK_MEMORY_PROPERTY_PROTECTED_BIT) printf("PROTECTED ");
}

static int has_ext(const VkExtensionProperties *exts, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++) {
        if (strcmp(exts[i].extensionName, name) == 0) return 1;
    }
    return 0;
}

static void probe_dma_heap(void) {
    printf("\n=== /dev/dma_heap/system ===\n");
    int hfd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (hfd < 0) {
        printf("open failed: errno=%d (%s)\n", errno, strerror(errno));
        return;
    }
    struct dma_heap_allocation_data req;
    memset(&req, 0, sizeof(req));
    req.len = 4096;
    req.fd_flags = O_RDWR | O_CLOEXEC;
    if (ioctl(hfd, DMA_HEAP_IOCTL_ALLOC, &req) < 0) {
        printf("DMA_HEAP_IOCTL_ALLOC failed: errno=%d (%s)\n", errno, strerror(errno));
        close(hfd);
        return;
    }
    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, (int)req.fd, 0);
    if (p == MAP_FAILED) {
        printf("alloc fd=%u ok, mmap failed: errno=%d (%s)\n", req.fd, errno, strerror(errno));
    } else {
        memset(p, 0x5a, 64);
        printf("alloc fd=%u + mmap OK (%p)\n", req.fd, p);
        munmap(p, 4096);
    }
    close((int)req.fd);
    close(hfd);
}

int main(void) {
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "vkprobe",
        .apiVersion = VK_API_VERSION_1_3,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkInstance inst = VK_NULL_HANDLE;
    VkResult r = vkCreateInstance(&ici, NULL, &inst);
    if (r != VK_SUCCESS) {
        printf("vkCreateInstance failed: %d\n", r);
        return 1;
    }

    uint32_t pn = 0;
    vkEnumeratePhysicalDevices(inst, &pn, NULL);
    printf("physical devices: %u\n", pn);
    if (pn == 0) {
        vkDestroyInstance(inst, NULL);
        return 2;
    }
    VkPhysicalDevice *pds = calloc(pn, sizeof(*pds));
    vkEnumeratePhysicalDevices(inst, &pn, pds);
    VkPhysicalDevice pd = pds[0];

    VkPhysicalDeviceDriverProperties drv = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT hostp = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT,
        .pNext = &drv,
    };
    VkPhysicalDeviceProperties2 p2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &hostp,
    };
    vkGetPhysicalDeviceProperties2(pd, &p2);
    printf("deviceName: %s\n", p2.properties.deviceName);
    printf("apiVersion: %u.%u.%u\n", VK_API_VERSION_MAJOR(p2.properties.apiVersion),
           VK_API_VERSION_MINOR(p2.properties.apiVersion),
           VK_API_VERSION_PATCH(p2.properties.apiVersion));
    printf("vendorID: 0x%04x deviceID: 0x%08x\n", p2.properties.vendorID, p2.properties.deviceID);
    printf("driverVersion: 0x%08x\n", p2.properties.driverVersion);
    printf("driverID: %d\n", drv.driverID);
    printf("driverName: %s\n", drv.driverName);
    printf("driverInfo: %s\n", drv.driverInfo);
    printf("minImportedHostPointerAlignment: %llu\n",
           (unsigned long long)hostp.minImportedHostPointerAlignment);

    uint32_t en = 0;
    vkEnumerateDeviceExtensionProperties(pd, NULL, &en, NULL);
    VkExtensionProperties *exts = calloc(en, sizeof(*exts));
    vkEnumerateDeviceExtensionProperties(pd, NULL, &en, exts);
    const char *watch[] = {
        "VK_KHR_dynamic_rendering",
        "VK_KHR_dynamic_rendering_local_read",
        "VK_EXT_attachment_feedback_loop_layout",
        "VK_EXT_attachment_feedback_loop_dynamic_state",
        "VK_EXT_shader_tile_image",
        "VK_EXT_rasterization_order_attachment_access",
        "VK_EXT_external_memory_host",
        "VK_KHR_external_memory_fd",
        "VK_EXT_external_memory_dma_buf",
        "VK_EXT_image_drm_format_modifier",
        "VK_EXT_image_compression_control",
        "VK_EXT_device_fault",
        "VK_EXT_robustness2",
        "VK_KHR_unified_image_layouts",
        NULL
    };
    printf("\n=== Extensions (%u total) ===\n", en);
    for (int i = 0; watch[i]; i++) {
        printf("  %s: %s\n", watch[i], has_ext(exts, en, watch[i]) ? "YES" : "NO");
    }

#ifndef VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR ((VkStructureType)1000232000)
typedef struct VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR {
    VkStructureType sType;
    void *pNext;
    VkBool32 dynamicRenderingLocalRead;
} VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR;
#endif

    VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR lr = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR,
    };
    VkPhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT fbl = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT,
        .pNext = &lr,
    };
    VkPhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT ro = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_FEATURES_EXT,
        .pNext = &fbl,
    };
    VkPhysicalDeviceShaderTileImageFeaturesEXT ti = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TILE_IMAGE_FEATURES_EXT,
        .pNext = &ro,
    };
    VkPhysicalDeviceFeatures2 f2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &ti,
    };
    vkGetPhysicalDeviceFeatures2(pd, &f2);
    printf("\n=== Features ===\n");
    printf("  dynamicRenderingLocalRead: %u\n", lr.dynamicRenderingLocalRead);
    printf("  attachmentFeedbackLoopLayout: %u\n", fbl.attachmentFeedbackLoopLayout);
    printf("  rasterizationOrderColorAttachmentAccess: %u\n", ro.rasterizationOrderColorAttachmentAccess);
    printf("  shaderTileImageColorReadAccess: %u\n", ti.shaderTileImageColorReadAccess);

    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    printf("\n=== Memory Heaps (%u) & Types (%u) ===\n", mp.memoryHeapCount, mp.memoryTypeCount);
    for (uint32_t i = 0; i < mp.memoryHeapCount; i++) {
        printf("  heap[%u]: %llu MiB flags=0x%x\n", i,
               (unsigned long long)(mp.memoryHeaps[i].size >> 20), mp.memoryHeaps[i].flags);
    }
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        printf("  type[%u]: heap=%u flags=0x%x (", i, mp.memoryTypes[i].heapIndex,
               mp.memoryTypes[i].propertyFlags);
        print_mem_flags(mp.memoryTypes[i].propertyFlags);
        printf(")\n");
    }

    int ext_host = has_ext(exts, en, "VK_EXT_external_memory_host");
    int ext_lr = has_ext(exts, en, "VK_KHR_dynamic_rendering_local_read");
    const char *enable[4];
    uint32_t enable_n = 0;
    if (ext_host) enable[enable_n++] = "VK_EXT_external_memory_host";
    if (ext_lr) enable[enable_n++] = "VK_KHR_dynamic_rendering_local_read";

    float qprio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0,
        .queueCount = 1,
        .pQueuePriorities = &qprio,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
        .enabledExtensionCount = enable_n,
        .ppEnabledExtensionNames = enable,
    };
    VkDevice dev = VK_NULL_HANDLE;
    r = vkCreateDevice(pd, &dci, NULL, &dev);
    if (r == VK_SUCCESS) {
        VkBufferCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = 65536,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        VkBuffer buf = VK_NULL_HANDLE;
        if (vkCreateBuffer(dev, &bci, NULL, &buf) == VK_SUCCESS) {
            VkMemoryRequirements mr;
            vkGetBufferMemoryRequirements(dev, buf, &mr);
            printf("\nbuffer memoryTypeBits: 0x%x (size=%llu align=%llu)\n", mr.memoryTypeBits,
                   (unsigned long long)mr.size, (unsigned long long)mr.alignment);
            vkDestroyBuffer(dev, buf, NULL);
        }
        VkImageCreateInfo imci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_B8G8R8A8_UNORM,
            .extent = { 256, 256, 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VkImage img = VK_NULL_HANDLE;
        if (vkCreateImage(dev, &imci, NULL, &img) == VK_SUCCESS) {
            VkMemoryRequirements mr;
            vkGetImageMemoryRequirements(dev, img, &mr);
            printf("image(OPT BGRA8) memoryTypeBits: 0x%x (size=%llu align=%llu)\n", mr.memoryTypeBits,
                   (unsigned long long)mr.size, (unsigned long long)mr.alignment);
            vkDestroyImage(dev, img, NULL);
        }

        if (ext_host) {
            printf("\n=== Host Pointer Import Probe (memfd) ===\n");
            PFN_vkGetMemoryHostPointerPropertiesEXT pfnProps =
                (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(
                    dev, "vkGetMemoryHostPointerPropertiesEXT");
            size_t len = 1024 * 1024;
            int mfd = (int)syscall(SYS_memfd_create, "vkprobe", MFD_CLOEXEC);
            if (mfd >= 0 && ftruncate(mfd, (off_t)len) == 0) {
                void *ptr = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
                if (ptr != MAP_FAILED && pfnProps) {
                    VkMemoryHostPointerPropertiesEXT props = {
                        .sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT,
                    };
                    VkResult pr = pfnProps(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                           ptr, &props);
                    printf("vkGetMemoryHostPointerPropertiesEXT: res=%d memoryTypeBits=0x%x ptr=%p\n",
                           pr, props.memoryTypeBits, ptr);
                    if (pr == VK_SUCCESS && props.memoryTypeBits != 0) {
                        uint32_t mt = (uint32_t)__builtin_ctz(props.memoryTypeBits);
                        VkImportMemoryHostPointerInfoEXT imp = {
                            .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
                            .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                            .pHostPointer = ptr,
                        };
                        VkMemoryAllocateInfo mai = {
                            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                            .pNext = &imp,
                            .allocationSize = len,
                            .memoryTypeIndex = mt,
                        };
                        VkDeviceMemory mem = VK_NULL_HANDLE;
                        VkResult ar = vkAllocateMemory(dev, &mai, NULL, &mem);
                        printf("vkAllocateMemory(type=%u): res=%d\n", mt, ar);
                        if (ar == VK_SUCCESS) {
                            void *mapped = NULL;
                            VkResult mr = vkMapMemory(dev, mem, 0, len, 0, &mapped);
                            printf("vkMapMemory: res=%d mapped=%p same_as_ptr=%s\n",
                                   mr, mapped, (mapped == ptr) ? "YES" : "NO(BOUNCE!)");
                            if (mr == VK_SUCCESS) vkUnmapMemory(dev, mem);
                            vkFreeMemory(dev, mem, NULL);
                        }
                    }
                    munmap(ptr, len);
                }
                if (mfd >= 0) close(mfd);
            } else {
                printf("memfd_create failed: errno=%d\n", errno);
            }
        }
        vkDestroyDevice(dev, NULL);
    } else {
        printf("vkCreateDevice failed: %d\n", r);
    }

    probe_dma_heap();
    free(exts);
    free(pds);
    vkDestroyInstance(inst, NULL);
    return 0;
}
