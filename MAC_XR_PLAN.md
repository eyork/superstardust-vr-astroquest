# MAC_XR_PLAN — mirroring the generic XR/Mac changes into AstroQuest

Status: **plan + one small opt-in gate implemented**. No behavior change to the OpenXR host,
no wholesale enable2 rewrite. All line numbers are against commit `a56f5b1` **plus** this
branch's two comment/gate edits, i.e. the working tree of `stardust/mac-xr-portability`.

Scope: only `AstroQuest/`. The recomp's own OpenXR bring-up is a separate piece of work; this
note is about making the *shared shadPS4 fork in AstroQuest* portable enough to reuse.

Non-negotiables driving the design (from `docs/BRIEF.md` / `docs/MAC_PORT_NOTES.md`):
in-process XR host; standard loader + `XR_RUNTIME_JSON`, no runtime hardcoding; no
`XR_FB_*`/`XR_OCULUS_*`/SteamVR-specific extension without a capability check and fallback;
all rendering Vulkan via `XR_KHR_vulkan_enable2`, sharing the emulator's `VkDevice`; no Win32
external-memory HANDLE sharing in the frame exporter; VR behind a default-off flag.

---

## 1. Why macOS is gated off, and what already works for KosmicKrisp

The *only* thing that switches the host off on macOS is the CMake option at
`shadps4-arm64-main/CMakeLists.txt:47` (now `:51`):

```cmake
cmake_dependent_option(ENABLE_OPENXR "Show the emulated headset's frames in a headset of this machine" ON "WIN32 OR CMAKE_SYSTEM_NAME STREQUAL \"Linux\";NOT ENABLE_BACHATA_RUNTIME" OFF)
```

`APPLE` is absent from the platform disjunction, so with `cmake_dependent_option`'s `FORCE`
behaviour the option is forced to `OFF` on a Mac. Everything else in the fork already has a
KosmicKrisp path, so this gate is the whole story for "macOS cannot build the host":

| Area | Mac support already present | Location |
|---|---|---|
| Minimum OS / deployment target | `set(CMAKE_OSX_DEPLOYMENT_TARGET 26.0 …)` "Minimum OS version for KosmicKrisp" | `CMakeLists.txt:10-14` |
| Flat Vulkan driver | `add_subdirectory(vulkan-loader)` + `mesa-kosmickrisp`, `libvulkan.dylib`, `libvulkan_kosmickrisp.dylib`, `kosmickrisp_mesa_icd.json` bundled | `CMakeLists.txt:1436-1460`; `externals/CMakeLists.txt:387-394` |
| ICD discovery | `setenv("VK_DRIVER_FILES", icd_path.c_str(), true)` | `vk_platform.cpp:282-292` |
| Surface | `VK_USE_PLATFORM_METAL_EXT` / `VK_EXT_METAL_SURFACE_EXTENSION_NAME` | `vk_platform.cpp:193-197` |
| Native window glue | `src/sdl_window_apple.mm` | `CMakeLists.txt:1322-1324` |
| 64-bit Intel guard | "KosmicKrisp only supports Apple Silicon" | `main.cpp:200-201` |
| OpenXR loader itself | The vendored OpenXR-SDK 1.1.63 loader has an `if(APPLE)` branch with `-Wl,-exported_symbols_list` and `openxr-loader.expsym` | `externals/openxr-sdk/src/loader/CMakeLists.txt:355-365` |
| Host sources / macro | `VR_LIBS` gets `openxr_host.cpp/.h`; `ENABLE_OPENXR_HOST` and `OpenXR::openxr_loader` linked | `CMakeLists.txt:789-791`, `:1353-1355` |

The host C++ has an `_WIN32`/else split only for audio-device enumeration
(`Narrow`, `AudioDeviceName`, `ActiveAudioDeviceEnding`, `XR_OCULUS_AUDIO_DEVICE_GUID_EXTENSION_NAME`
in `openxr_host.cpp:175-300` and `:573-575`) and for the Win32 vs fd external-memory
extension name list (`:80-93`). Both compile on macOS as the `#else` branch. So adding
`APPLE` to the gate makes the host **compile** there; it does not make it *work* yet, because
of item 2.

### What was changed (small, safe, self-contained piece)

- `CMakeLists.txt:49-51`: new `option(STARDUST_ENABLE_MAC_OPENXR … OFF)` and the
  `ENABLE_OPENXR` condition extended with `OR (APPLE AND STARDUST_ENABLE_MAC_OPENXR)`.
  `# stardust:` marked. Windows/Linux defaults are byte-for-byte the same condition apart
  from the added disjunct; macOS stays `OFF` unless the user passes
  `-DSTARDUST_ENABLE_MAC_OPENXR=ON`.
- `openxr_host.cpp:45-47` and `:71-73`: `# stardust:` comments recording that v1 enable is
  still in use and that the candidate extension lists are not imported/exported by the host.
  No code change.
- Verified the dependency expression in isolation with `cmake -P` on CMake 3.31:
  simulated Apple (`WIN32=FALSE`, `APPLE=TRUE`, `CMAKE_SYSTEM_NAME=Darwin`) gives
  `ENABLE_OPENXR=OFF` with the new option off and `ENABLE_OPENXR=ON` with it on. Windows
  simulation still gives `ON` in both cases. (Full Windows build verification = item 6.)

Deliberately **not** done: any change to `CreateInstance`, `FindSystem`, `EnsureSession`,
`CopyFrame`, the renderer's device creation, or the extension lists' contents.

---

## 2. Current create-instance / create-session path (exact call sites)

All references are `src/core/vr/openxr_host.cpp` unless stated otherwise.

1. `OpenXrHost::Connect()` (`:2756`) reads env, calls `CreateInstance()` (`:2787`).
2. `Impl::CreateInstance()` (`:546`):
   - `xrEnumerateInstanceExtensionProperties` (`:548`, `:552`) → local `has(name)` lambda.
   - **Requires v1**: `if (!has(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME))` (`:558`), then
     `std::vector<const char*> extensions{XR_KHR_VULKAN_ENABLE_EXTENSION_NAME};` (`:562`).
   - Optional, behind `enable_if_offered`: `XR_EXT_HAND_TRACKING_EXTENSION_NAME` (`:570`),
     `XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME` (`:571`), and on Win32
     `XR_OCULUS_AUDIO_DEVICE_GUID_EXTENSION_NAME` (`:573-575`).
   - `xrCreateInstance(&info, &instance)` (`:583`), `xrGetInstanceProperties` (`:590`).
3. `Connect()` seeds `instance_extensions`/`device_extensions` from
   `UsualInstanceExtensions`/`UsualDeviceExtensions` (`:2793-2801`, arrays at `:74-96`).
   These are *candidates*, not handles: the renderer filters them.
4. `Impl::FindSystem()` (`:609`): `xrGetSystem` (`:620`), `xrGetSystemProperties` (`:644`),
   then the **v1 requirement/extension queries**:
   - `PFN_xrGetVulkanGraphicsRequirementsKHR` via `GetFunction` (`:659-660`),
     `xrGetVulkanGraphicsRequirementsKHR(instance, system, &requirements)` (`:663`).
   - `names_from("xrGetVulkanInstanceExtensionsKHR")` and
     `names_from("xrGetVulkanDeviceExtensionsKHR")` (`:680-681`), appended to the two lists
     at `:683-690` under `names_mutex`.
5. Renderer consumes those lists:
   - `vk_platform.cpp:215-226` appends `VulkanInstanceExtensions()` to the instance
     extension list; `:228-240` erases anything the driver does not enumerate.
   - `vk_platform.cpp:423-437` builds `vk::InstanceCreateInfo` and calls
     `vk::createInstanceUnique`.
   - `vk_instance.cpp:119-136` calls `OpenXrHost::PreferredPhysicalDevice(*instance)`
     before choosing a GPU; `PreferredPhysicalDevice` (`:2844-2856`) uses
     **v1** `xrGetVulkanGraphicsDeviceKHR` (`:2848-2852`).
   - `vk_instance.cpp:269-274` fetches `VulkanDeviceExtensions()`;
     `:475-481` adds each via `add_extension(name)` only if the driver enumerates it
     (`add_extension` at `:276-289`).
   - `vk_instance.cpp:486-519` picks the graphics queue family and creates
     **two** queues when `ENABLE_OPENXR_HOST` (one for the runtime); `:524-530` builds
     `vk::DeviceCreateInfo`; `:725-730` calls `physical_device.createDeviceUnique`.
6. `vk_presenter.cpp:785-799` calls `OpenXrHost::Start({instance, physical_device, device,
   queue, queue_family, queue_index, title_timeline})`. From here on the host uses the
   emulator's `VkInstance`/`VkPhysicalDevice`/`VkDevice` directly.
7. `Impl::EnsureSession()` (`:824`):
   - rechecks the GPU with **v1** `xrGetVulkanGraphicsDeviceKHR` (`:847-859`);
   - `XrGraphicsBindingVulkanKHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR}` (`:861`) filled
     with the emulator's handles (`:862-866`);
   - `xrCreateSession(instance, &session_info, &session)` (`:875`) under `QueueMutex()`.
8. `EnsureSwapchain()` (`:2199`) uses `xrEnumerateSwapchainFormats`, `xrCreateSwapchain`
   (`:2253`), `XrSwapchainImageVulkanKHR` (`:2257`).
9. `CopyFrame()` (`:2281`) records a `vk::Image` copy/blit from the title's image into the
   runtime's swapchain image on the shared queue, waiting on `graphics.title_timeline` only
   when the runtime has its own queue (`:2443-2458`). The host's own target images are plain
   `device.createImage` + `allocateMemory` + `bindImageMemory` (`:2664-2729`) — **no external
   memory/semaphore/fence objects and no Win32 HANDLEs anywhere in the frame path**.

**Why this fails on a runtime that only implements enable2:** step 2 hard-fails without
`XR_KHR_vulkan_enable`. enable2 is a distinct extension name — in the vendored header
(`externals/openxr-sdk/include/openxr/openxr_platform.h:220-223`):

```c
#define XR_KHR_vulkan_enable 1
#define XR_KHR_vulkan_enable_SPEC_VERSION 10
#define XR_KHR_VULKAN_ENABLE_EXTENSION_NAME "XR_KHR_vulkan_enable"
```

and at `:462-465`:

```c
#define XR_KHR_vulkan_enable2 1
#define XR_KHR_vulkan_enable2_SPEC_VERSION 4
#define XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME "XR_KHR_vulkan_enable2"
```

An OXRSys-style runtime with only the latter would be rejected at `:558` before a system
is even looked for. This is the single highest-value thing to fix for reuse.

---

## 3. enable2 migration plan (do not implement without a runtime to test against)

### 3.0 Facts from the vendored header (quoted, not guessed)

`openxr_platform.h:474-511`:

```c
typedef struct XrVulkanInstanceCreateInfoKHR {
    XrStructureType                   type;
    const void* XR_MAY_ALIAS          next;
    XrSystemId                        systemId;
    XrVulkanInstanceCreateFlagsKHR    createFlags;
    PFN_vkGetInstanceProcAddr         pfnGetInstanceProcAddr;
    const VkInstanceCreateInfo*       vulkanCreateInfo;
    const VkAllocationCallbacks*      vulkanAllocator;
} XrVulkanInstanceCreateInfoKHR;

typedef struct XrVulkanDeviceCreateInfoKHR {
    XrStructureType                 type;
    const void* XR_MAY_ALIAS        next;
    XrSystemId                      systemId;
    XrVulkanDeviceCreateFlagsKHR    createFlags;
    PFN_vkGetInstanceProcAddr       pfnGetInstanceProcAddr;
    VkPhysicalDevice                vulkanPhysicalDevice;
    const VkDeviceCreateInfo*       vulkanCreateInfo;
    const VkAllocationCallbacks*    vulkanAllocator;
} XrVulkanDeviceCreateInfoKHR;

typedef XrGraphicsBindingVulkanKHR XrGraphicsBindingVulkan2KHR;    // :495
typedef struct XrVulkanGraphicsDeviceGetInfoKHR {
    XrStructureType             type;
    const void* XR_MAY_ALIAS    next;
    XrSystemId                  systemId;
    VkInstance                  vulkanInstance;
} XrVulkanGraphicsDeviceGetInfoKHR;                                 // :497-502

typedef XrResult (XRAPI_PTR *PFN_xrCreateVulkanInstanceKHR)(XrInstance instance, const XrVulkanInstanceCreateInfoKHR* createInfo, VkInstance* vulkanInstance, VkResult* vulkanResult);
typedef XrResult (XRAPI_PTR *PFN_xrCreateVulkanDeviceKHR)(XrInstance instance, const XrVulkanDeviceCreateInfoKHR* createInfo, VkDevice* vulkanDevice, VkResult* vulkanResult);
typedef XrResult (XRAPI_PTR *PFN_xrGetVulkanGraphicsDevice2KHR)(XrInstance instance, const XrVulkanGraphicsDeviceGetInfoKHR* getInfo, VkPhysicalDevice* vulkanPhysicalDevice);
typedef XrResult (XRAPI_PTR *PFN_xrGetVulkanGraphicsRequirements2KHR)(XrInstance instance, XrSystemId systemId, XrGraphicsRequirementsVulkanKHR* graphicsRequirements);
```

Also `XrSwapchainImageVulkan2KHR` and `XrGraphicsRequirementsVulkan2KHR` are plain typedefs
of their v1 counterparts (`:504`, `:506`), and `XR_KHR_vulkan_enable2` has **no**
`xrGetVulkanInstanceExtensionsKHR`/`xrGetVulkanDeviceExtensionsKHR` equivalent: enable2
passes the `VkInstanceCreateInfo`/`VkDeviceCreateInfo` to the runtime, which augments them.
That is the key design constraint — see Phase 3.

### 3.1 Phase 1 — capability negotiation at instance creation (low risk, do first)

At `openxr_host.cpp:548-562`, replace the single hard v1 requirement with an enumeration of
both names and record which one the runtime offers:

```cpp
// stardust: pseudo-code, NOT yet implemented
const bool has_v1 = has(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
const bool has_v2 = has(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
vk_enable_mode = env-forced if set, else has_v2 ? V2 : (has_v1 ? V1 : None);
```

- Env override, default unset: `STARDUST_XR_VULKAN_ENABLE=1|2` (forces a mode for tests and
  for runtimes that advertise both but behave better with one). Default keeps today's
  order (v1 first, v2 second) so Windows/Linux VR is unchanged.
- If neither is offered, keep the current warning/return-false at `:558-561`.
- Add the chosen extension name to `extensions` at `:562` instead of always v1.
- No renderer changes: the `XrInstance` creation itself is otherwise identical.

### 3.2 Phase 2 — v2-only requirement and GPU queries (medium risk, no handle change)

These two can be swapped without changing who owns the Vulkan handles:

- `FindSystem()` `:659-663`: prefer `PFN_xrGetVulkanGraphicsRequirements2KHR` /
  `xrGetVulkanGraphicsRequirements2KHR`; the output struct is the same
  `XrGraphicsRequirementsVulkanKHR`, so the log at `:688-696` is unchanged.
- `PreferredPhysicalDevice()` `:2848-2852` and `EnsureSession()` `:847-859`: prefer
  `PFN_xrGetVulkanGraphicsDevice2KHR` with `XrVulkanGraphicsDeviceGetInfoKHR{
  XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR, nullptr, system, (VkInstance)instance }`.
  The returned `VkPhysicalDevice` is used exactly as before.
- Use `GetFunction` (`:129-133`) so nothing is linked directly; fall back to the v1 names
  when the v2 pointer is null, and vice versa.

### 3.3 Phase 3 — extension discovery and actual VkInstance/VkDevice creation (the real work)

This is where "sharing the emulator's device" and enable2 interact. Today the renderer creates
the Vulkan handles first and the host borrows them (`vk_presenter.cpp:790-798`). enable2 wants
the runtime to create them from a `VkInstanceCreateInfo`/`VkDeviceCreateInfo` it can augment.
The safe migration is therefore an **adoption** refactor, behind
`STARDUST_XR_VULKAN_ENABLE=2` (and a compile-time `STARDUST_XR_ENABLE2` macro if a build-time
split is preferred), defaulting to the current v1 path:

1. Keep the renderer as the *owner* of `vk::UniqueInstance` (`vk_instance.h:557`) and
   `vk::Device`, so all downstream code is untouched. Change only the two creation calls:
   - `vk_platform.cpp:423-437`: build `vk::InstanceCreateInfo` as today, but when enable2 is
     active call
     `xrCreateVulkanInstanceKHR(xrInstance, {XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR, nullptr,
     systemId, 0, pfnGetInstanceProcAddr, &vulkanCreateInfo, nullptr}, &vkInstance, &vkResult)`
     and adopt `vkInstance` into the `vk::UniqueInstance`. `pfnGetInstanceProcAddr` is the
     function from `vk_platform.cpp:294-296`'s `vk::detail::DynamicLoader`. Check both the
     `XrResult` and the returned `VkResult` (`vulkanResult` is a separate out-param).
   - `vk_instance.cpp:524-530, 725-730`: build `vk::DeviceCreateInfo` as today (including the
     two queues at `:506-519`), then call `xrCreateVulkanDeviceKHR` with
     `vulkanPhysicalDevice`, adopting the returned `VkDevice`. Re-run
     `VULKAN_HPP_DEFAULT_DISPATCHER.init(*device)` at `:732`.
2. Because enable2 augments the create infos, stop pre-seeding the runtime's extension names
   from `xrGetVulkan*ExtensionsKHR` in `FindSystem()` `:680-690` when in enable2 mode — the
   runtime adds them itself. Keep `UsualInstanceExtensions`/`UsualDeviceExtensions` (`:74-96`)
   as candidates only, filtered by the renderer as today. Keep the v1 queries as a fallback
   path; they are not part of enable2.
3. GPU choice ordering changes: with enable2 the `XrVulkanInstanceCreateInfoKHR` needs a
   `systemId`, so `FindSystem()` (`:609`) must run before Vulkan instance creation. Today
   `Connect()` (`:2756`) creates the XrInstance and only opportunistically calls FindSystem;
   the renderer creates VkInstance later. Add an explicit "ensure system before VkInstance"
   hook, called from `vk_platform.cpp:278` / `vk_instance.cpp:107` only when enable2 mode is
   active. In v1 mode keep the existing ordering exactly.
4. Session binding at `EnsureSession()` `:861-866` needs no struct change
   (`XrGraphicsBindingVulkan2KHR` is a typedef of `XrGraphicsBindingVulkanKHR`), but must use
   `XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR` and the same shared handles. Swapchain structs are
   typedefs too (`:2257`), so `EnsureSwapchain`/`CopyFrame` are untouched.
5. Verification before flipping any default: run with a runtime that exposes enable2 and an
   ICD from KosmicKrisp; confirm the runtime does not reject the two-queue `DeviceCreateInfo`
   and that `xrCreateSession` succeeds with the adopted device. Do **not** assume OXRSys
   supports `VK_KHR_external_*` — see §4.

### 3.4 What must stay unchanged

- The frame path (`CopyFrame` `:2281`, `Create` `:2664`) — ordinary Vulkan image copy on the
  shared queue, no external handles.
- `OwnQueue()`/`QueueMutex()` (`:410-421`) and the timeline-semaphore wait (`:2443-2458`).
- All head/controller logic, env flags, and the XrAction bindings.
- Windows/Linux default behavior.

---

## 4. Vendor/Win32-specific Vulkan extensions and the capability-check layer

Every external-memory-related Vulkan extension in the VR host is a **name in a candidate
list**, not a used object:

`openxr_host.cpp:74-96`:

```cpp
constexpr const char* UsualInstanceExtensions[] = {
    "VK_KHR_get_physical_device_properties2",
    "VK_KHR_external_memory_capabilities",
    "VK_KHR_external_semaphore_capabilities",
    "VK_KHR_external_fence_capabilities",
};
constexpr const char* UsualDeviceExtensions[] = {
    "VK_KHR_dedicated_allocation",    "VK_KHR_get_memory_requirements2",
    "VK_KHR_bind_memory2",            "VK_KHR_external_memory",
#ifdef _WIN32
    "VK_KHR_external_memory_win32",   "VK_KHR_external_semaphore",
    "VK_KHR_external_semaphore_win32", "VK_KHR_external_fence",
    "VK_KHR_external_fence_win32",    "VK_KHR_timeline_semaphore",
    "VK_KHR_win32_keyed_mutex",       "VK_KHR_image_format_list",
#else
    "VK_KHR_external_memory_fd",      "VK_KHR_external_semaphore",
    "VK_KHR_external_semaphore_fd",   "VK_KHR_external_fence",
    "VK_KHR_external_fence_fd",       "VK_KHR_timeline_semaphore",
    "VK_KHR_image_format_list",
#endif
    "VK_KHR_maintenance1",            "VK_KHR_maintenance2",
    "VK_KHR_multiview",               "VK_KHR_create_renderpass2",
};
```

Consumers (both already capability-check by enumerating the driver first):

| Extension family | Where it is requested | Driver check | Used by host code? | Mac/OXRSys action |
|---|---|---|---|---|
| `VK_KHR_external_memory_capabilities`, `_semaphore_capabilities`, `_fence_capabilities` (instance) | `UsualInstanceExtensions` `:75-77` → `vk_platform.cpp:215-226` | `vk_platform.cpp:228-240` `std::erase_if` against `vkEnumerateInstanceExtensionProperties` | No | Skip if not enumerated; no fallback needed |
| `VK_KHR_external_memory` / `_semaphore` / `_fence` (device) | `UsualDeviceExtensions` `:81-93` → `vk_instance.cpp:475-481` | `add_extension` at `vk_instance.cpp:276-289` checks `available_extensions` | No | Same skip; already safe |
| `VK_KHR_external_memory_win32`, `_semaphore_win32`, `_fence_win32`, `VK_KHR_win32_keyed_mutex` | `#ifdef _WIN32` branch `:84-87` | same as above | No — no `HANDLE`/`Win32` import/export in `openxr_host.cpp` | Never compiled on Mac. Leave Windows as is. |
| `VK_KHR_external_memory_fd`, `_semaphore_fd`, `_fence_fd` | `#else` branch `:89-92` (Mac takes this) | same as above | No | Do not assume KosmicKrisp exposes them; the filter drops them. If a future runtime *requires* them, that is a runtime capability failure, not a compile issue. |
| `VK_EXT_external_memory_dma_buf` (+ fd) | `vk_instance.cpp:473-474` `external_memory_dma_buf` | `add_extension` | Only the Quest/host-link path (`vk_vr_exporter.cpp:38`, `:64-80` `fd`/`munmap` under `__linux__`) | Nothing to change for Mac; keep the CPU-copy fallback in `vk_vr_exporter.cpp` |
| `VK_KHR_timeline_semaphore` | `UsualDeviceExtensions` `:85`/`:92`; used via `vk::Semaphore` in `Graphics::title_timeline` (`openxr_host.h:52-55`) | `add_extension` in `vk_instance.cpp` (Vulkan 1.2 core in practice) | Yes — only as a normal timeline semaphore on the shared device, not exported | Keep; this is core in Vulkan 1.2 and KosmicKrisp targets 1.3 |
| `VK_EXT_HAND_TRACKING`, `XR_FB_DISPLAY_REFRESH_RATE`, `XR_OCULUS_AUDIO_DEVICE_GUID` | `openxr_host.cpp:570-575` | `enable_if_offered` at `:566-569`; Win32-only for the audio GUID | n/a (XR, not Vulkan) | Already behind `has()`; OXRSys without `XR_FB_*` works with `has_refresh_rate=false` |

Proposed capability-check layer (design only):

- Introduce a single helper in `Impl`, e.g.
  `std::vector<std::string> FilterAvailable(const std::vector<std::string>& candidates,
  const std::vector<std::string>& offered, const char* log_tag)` that returns only names the
  driver/runtime actually enumerates and logs each skip once at INFO. Use it for both the
  instance list (`vk_platform.cpp:215-226`) and device list (`vk_instance.cpp:475-481`) so
  the two sites share the same rule instead of duplicating `add_extension`/`erase_if`.
- Gate the whole candidate seeding with a default-off env
  `STARDUST_XR_EXT_CANDIDATES=0|1` (default `1` = today's behavior; `0` = host contributes
  no extra names, runtime-driven only). This gives a clean Mac experiment: with `=0`,
  enable2 is free to add exactly what it needs and no guessed extension is requested.
- For any *future* code that actually imports/exports memory (there is none today), require
  an explicit capability object (e.g. `struct InteropCaps { bool external_memory_win32,
  external_memory_fd, keyed_mutex; }` filled from `vk::PhysicalDevice::enumerateDeviceExtensionProperties`)
  and a CPU-copy fallback in `CopyFrame()` before enabling it on Mac. This matches the brief's
  "no Windows external-memory HANDLE sharing; portable CPU-copy fallback".

**Runtime-name heuristics (not hardcoding, but review for OXRSys):** the host never requires
VDXR/SteamVR and never links to them, but two defaults are keyed to a runtime name:
`renew_unwanted` defaults to `runtime_name.starts_with("VirtualDesktopXR")`
(`openxr_host.cpp:600-604`, overridable with `SHADPS4_XR_RENEW_UNWANTED`), and the streamed
audio-device name suffix defaults to `"(Virtual Desktop Audio)"` (`:731-735`, Win32-only and
overridable with `SHADPS4_XR_STREAM_AUDIO`). With OXRSys both should be set explicitly via
env; no code change is needed for them to be harmless.

**Conclusion for item 3:** there is no vendor/Win32 Vulkan extension *used* by the VR host
today; the only Win32-specific items are candidate names and the Windows-only audio-device
COM code, both already behind `#ifdef _WIN32` or a runtime capability check. The layer above
is about making that explicit and centralized before the enable2 work adds new names.

---

## 5. Flags/env introduced or planned

| Switch | Kind | Default | Purpose |
|---|---|---|---|
| `STARDUST_ENABLE_MAC_OPENXR` | CMake option | OFF | Allow the host to build on macOS. **Implemented.** |
| `STARDUST_XR_VULKAN_ENABLE` | env `1|2` | unset (= current v1-first) | Force v1 vs enable2 mode for tests. **Planned.** |
| `STARDUST_XR_ENABLE2` | CMake macro | off | Compile-time split if two code paths must coexist. **Planned.** |
| `STARDUST_XR_EXT_CANDIDATES` | env `0|1` | 1 | Whether the host contributes its candidate extension names. **Planned.** |

Existing env knobs (`SHADPS4_OPENXR`, `SHADPS4_XR_*`) stay as they are. Frame pacing is already
read from `XrFrameState::predictedDisplayPeriod` (`openxr_host.cpp:1776-1789`) with an optional
`xrGetDisplayRefreshRateFB` — nothing bakes in 72 Hz; do not add a hardcoded rate for Mac.

---

## 6. Verification / build status (measurements)

- CMake option logic, isolated `cmake -P`: Windows-like `ENABLE_OPENXR=ON`; simulated
  Apple (`WIN32=FALSE`, `APPLE=TRUE`, `CMAKE_SYSTEM_NAME=Darwin`) gives `OFF` with the new
  option unset and `ON` with `-DSTARDUST_ENABLE_MAC_OPENXR=ON`.
- Real project configure with MSYS2 clang64 + Ninja (CMake 4.4.4, clang 23.1.3,
  `CMAKE_BUILD_TYPE=Release`), into `AstroQuest/build/msys-clang64`:
  **success**, `CONFIGURE_EXIT=0` (configure 324.7 s, generate 18.9 s). Cache:
  `ENABLE_OPENXR:BOOL=ON`, `STARDUST_ENABLE_MAC_OPENXR:BOOL=OFF`,
  `ENABLE_BACHATA_RUNTIME:BOOL=OFF` — i.e. Windows defaults unchanged.
- `ninja CMakeFiles/shadps4.dir/src/core/vr/openxr_host.cpp.obj`: **success**, object
  produced (466,957 bytes), compiled with `-DENABLE_OPENXR_HOST`. This is the file carrying
  the new `// stardust:` comments.
- `ninja openxr_loader`: **success**, `NINJA_EXIT=0`, produced
  `externals/openxr-sdk/src/loader/libopenxr_loader.a` (20 steps).
- Full `ninja shadps4` (**final check**): `BUILD_EXIT=1`, stopped at step 227/1856. All five
  failing targets are vendored `externals/libressl/crypto` C files, with
  `error: call to undeclared function 'be32toh' / 'htobe32' / 'be64toh' / 'htobe64' /
  'le32toh' / 'htole32'` from `crypto_internal.h:181-256`. This is an MSYS2 clang64/libressl
  header incompatibility in untouched vendored code (no `_GNU_SOURCE`), **not** a failure in
  `openxr_host.cpp`, the CMake gate, or the OpenXR loader. Its log is
  `AstroQuest/build/msys-clang64-build.log`. No vendored file was patched for it (out of
  scope). The project's documented toolchain is its own `tools/llvm` + `tools/winsdk` via
  `tools/env-win.sh`, which are not checked out in this workspace; MSYS2 clang64 was the
  available substitute.
- Mac build cannot be executed here (no macOS host/SDK). The compile-surface reasoning in
  §1 is source-based, not a build claim.

## 7. Patch/overlay list for rebasing onto another shadPS4 snapshot

Every edit in this milestone, all marked `stardust`:

| File | What changed | Marker |
|---|---|---|
| `shadps4-arm64-main/CMakeLists.txt:49-51` | `STARDUST_ENABLE_MAC_OPENXR` option + extended `ENABLE_OPENXR` gate | `# stardust:` |
| `shadps4-arm64-main/src/core/vr/openxr_host.cpp:45-47` | v1-only note + link to this plan | `// stardust:` |
| `shadps4-arm64-main/src/core/vr/openxr_host.cpp:71-73` | candidate-extension note (no HANDLE sharing) | `// stardust:` |
| `AstroQuest/MAC_XR_PLAN.md` | new file (this document) | n/a |

No other vendored file was touched. Base: AstroQuest `main` at `a56f5b1` (different from the
recomp snapshot `b4e7ae7`), branch `stardust/mac-xr-portability`.
