# Pipeline cache ownership and persistence utilities (#330)

`<terreate/graphics/pipeline_cache.hpp>` provides an explicit `vk::PipelineCache` owner, the compatibility
check of cache data, export and merge. It exists so an application can shorten pipeline creation at startup
(or in a build step that warms a cache) **without** the library deciding anything about where data lives.
There is no global cache, no registry, no background thread, and the Graphics module never reads or writes a
file: the application passes bytes in and receives bytes out.

A pipeline never needs a cache. `createComputePipeline(device, shader, layout, description)` and the graphics
equivalent keep passing a null cache; a cache is an optimization the application opts into through the
explicit cache overloads of [#399 D1](pipeline.md#explicit-pipeline-cache-399-d1).

## API

| Item | Purpose |
| --- | --- |
| `createPipelineCache(device, PipelineCacheDescription)` | One move-only `PipelineCache` (Device parent, `correlatedWith`, `configuration()`, `nativeHandle()`). |
| `PipelineCacheDescription` | `initial_data` (a borrowed byte span, empty creates an empty cache), `max_initial_data_bytes` (default `default_max_pipeline_cache_data_bytes`, 256 MiB), `externally_synchronized`. |
| `checkPipelineCacheData(bytes, identity or vk::PhysicalDeviceProperties)` | Pure CPU. A structured `PipelineCacheCompatibility`; usable without creating anything. |
| `pipelineCacheIdentity(properties)` | `vendorID`, `deviceID` and `pipelineCacheUUID` of a physical device. |
| `pipelineCacheMetadata(capabilities)` | The identity plus `apiVersion`, `driverVersion` and, where `VkPhysicalDeviceDriverProperties` was available, driver id, name and info. For the application to store next to a blob. Informational: only the identity is checked. |
| `PipelineCache::getData(max_bytes)` | `Result<std::vector<std::byte>>`. |
| `PipelineCache::info()` | `PipelineCacheInfo`: the data size and the compatibility observation against the cache's device. |
| `mergePipelineCaches(device, destination, sources)` | `vkMergePipelineCaches`. |

### Using the wrapper with the pipeline hook

```cpp
auto cache = createPipelineCache(device);               // or from stored bytes, see below
auto pipeline = createComputePipeline(device, shader, *layout, description, cache->nativeHandle());
```

`nativeHandle()` is a `vk::PipelineCache`, exactly what the hook takes: no convenience overload was added
because none would remove friction. The hook's contract is unchanged: it borrows the cache for the call and
does not verify provenance, so the cache must come from the same `Device` (`PipelineCache::correlatedWith`
answers that).

### Export

`getData()` runs the two-call `vkGetPipelineCacheData` protocol. If the cache grows between the calls the
driver answers `VK_INCOMPLETE`; the size is then queried again, up to four attempts, and then the result is
`data_unstable` (stop concurrent pipeline creation and retry). Data larger than `max_bytes` (default 256 MiB)
is `data_too_large`. The bytes start with the Vulkan cache header, so they carry their own observation:
`checkPipelineCacheData(bytes, properties)` or `cache.info()` read it back, and
`pipelineCacheMetadata(device.plan()->capabilities())` gives the driver facts the application can write beside
the file.

### Import and the compatibility check

The header of version one is 32 bytes, little-endian: `headerSize`, `headerVersion`
(`VK_PIPELINE_CACHE_HEADER_VERSION_ONE`), `vendorID`, `deviceID` and the 16-byte `pipelineCacheUUID`.
`checkPipelineCacheData` decodes it without reading beyond the data (lengths are compared as `size_t`, so a
header size of `0xFFFFFFFF` cannot wrap) and returns `PipelineCacheCompatibility{kind, data_size, observed,
expected}`. The checks run in this order:

| `kind` | When |
| --- | --- |
| `header_truncated` | fewer than 8 bytes; or, after the version check passed, the header size field is below 32 or above the data size; or fewer than 32 bytes. Words that are present are still decoded in `observed`, the rest is zero. A header size above 32 within the data is tolerated. |
| `unsupported_header_version` | `headerVersion` is not version one (judged as soon as 8 bytes exist, before the size checks). |
| `vendor_mismatch` | `vendorID` differs. |
| `device_mismatch` | `deviceID` differs. |
| `uuid_mismatch` | `pipelineCacheUUID` differs (a different driver build or device). |
| `matches` | all of the above agree. |

`createPipelineCache` runs this check against the Device's physical device **before** `vkCreatePipelineCache`.
**Incompatible data fails creation by default** with the matching named `PipelineCacheError`
(`header_truncated`, `unsupported_header_version`, `vendor_mismatch`, `device_mismatch`, `uuid_mismatch`);
an oversized blob fails with `initial_data_too_large`. Nothing is ignored silently and there is no automatic
fallback: the application calls `checkPipelineCacheData` if it wants the observed and expected values, then
decides, typically to delete the stale blob and call `createPipelineCache(device)` with no data.

```cpp
PipelineCacheDescription description;
description.initial_data = stored_bytes;                 // read by the application, from wherever
auto cache = createPipelineCache(device, description);
if (!cache && cache.error().code().category() == pipeline_cache_error_category()) {
  // stale or foreign blob: the application decides; here, start empty and record the miss
  cache = createPipelineCache(device);
}
```

The check only proves the header. The payload is judged by the driver; the library does not parse it.

### Merge

`mergePipelineCaches(device, destination, sources)` copies the entries of the sources into the destination
(`vkMergePipelineCaches`), for example to combine caches filled by several threads or build jobs. Validated
before the native call: the destination and every source are live and belong to `device`
(`invalid_cache`, `parent_mismatch`), the source list has between 1 and `max_pipeline_cache_merge_sources`
(4096) entries and the destination is not one of them (`invalid_merge`, the Vulkan self-merge rule). Duplicate
sources are accepted: merging is idempotent. All caches of one Device carry the same header identity, so
there is no data check. The application synchronizes the caches.

### The externally synchronized flag

`externally_synchronized` sets `VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT`, which is core in
Vulkan 1.3 behind the `pipelineCreationCacheControl` feature. It is accepted only when the Device **enabled**
that feature (request it in `DeviceDescription::optional_features_13` or `required_features_13`); otherwise
creation fails with `externally_synchronized_not_enabled`, before the native call. The flag moves the
synchronization duty to the application: such a cache must not be used by two calls at once.

## Responsibilities

The library guarantees:

- the header of initial data is checked against the Device's physical device before the native call;
- incompatible, truncated, oversized or foreign data is never a success: it is a named error, and the
  structured observation is available without creating anything;
- no file or network I/O, no global state, no hidden cache, no background work, no automatic persistence;
- pipeline creation works without any cache;
- the merge, flag and parent checks listed above.

The application owns:

- **where and when to persist**: reading and writing the bytes (for example at shutdown, or in a build step),
  the file format around them, and what to store next to them (`pipelineCacheMetadata`);
- **invalidation**: after a driver update, a GPU change or any `uuid_mismatch`, the old blob is stale. The
  header check catches the identity changes; whether an old but compatible blob is still worth keeping is the
  application's policy;
- **concurrent access to the file**: two processes writing one cache file, atomic replacement and locking
  are not handled here, and neither is host synchronization of a `PipelineCache` (nothing is locked);
- **security of stored data**: a cache blob read from storage the application does not fully control is
  **hostile input to the driver**. The header check is not an integrity or authenticity check and does not
  make a crafted payload safe; drivers have been known to mis-parse malformed cache data. Sign or hash the
  blob in the application, keep it in storage only the application can write, and set a size bound
  (`max_initial_data_bytes`) fitting the application;
- **lifetime**: destroying a cache while a pipeline creation uses it, and the order Device after cache.

## The lower-level equivalent with native Vulkan calls

Everything above can be done with the native API, and the wrapper's native handle can be mixed with it:

```cpp
// Create from stored data: the header check is the application's.
VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
info.initialDataSize = bytes.size();
info.pInitialData = bytes.data();
VkPipelineCache cache = VK_NULL_HANDLE;
vkCreatePipelineCache(device, &info, nullptr, &cache);

// Export: query the size, read, repeat on VK_INCOMPLETE.
size_t size = 0;
vkGetPipelineCacheData(device, cache, &size, nullptr);
std::vector<std::byte> out(size);
vkGetPipelineCacheData(device, cache, &size, out.data());

// Merge, then destroy.
vkMergePipelineCaches(device, destination, 1, &source);
vkDestroyPipelineCache(device, cache, nullptr);
```

Vulkan lets `vkCreatePipelineCache` accept initial data the implementation cannot use (it then starts empty)
and reports success either way, so a native call alone does not tell the application that the data was
ignored; the wrapper makes the header-level cases an explicit result.

## Tests

`graphics.pipeline_cache.cpu` (no device): hand-built blobs for every mismatch kind, each truncation, the
header version, the size limit, 32-bit and `size_t` extreme lengths, the metadata copy. `graphics.pipeline_cache`
(GPU, validation layer required and silent): an empty cache, a compute pipeline created through the hook, export,
compatibility with the same device, a second cache from the data and a pipeline through it, a pipeline
without a cache, tampered headers refused by name, the size limit, merge and its refusals, and the
externally-synchronized flag on a Device that did not enable `pipelineCreationCacheControl` (refused by name)
and on one that did. A capability the device lacks prints a `note=SKIP` line with its reason. The installed-package
smoke consumer links the API.

## Not provided

No file or stream helpers, no cache directory, no compression or signing, no cache-aware pipeline factory, no
automatic merge of caches across threads, no `VK_EXT_pipeline_creation_cache_control`-style "fail on a cache
miss" pipeline flag (a separate pipeline-creation concern), and no validation of the payload beyond the header.

The `VK_INCOMPLETE` retry and `data_unstable` paths of `getData` cannot be driven without a growing cache
race and are not covered by a test; allocation failure of the export buffer propagates as an exception
(as `std::bad_alloc`) rather than a named error.

## Threading

No thread affinity, no lock, no global, no background thread (the page already says so); nothing is tested concurrently.
**Externally synchronized** means the application serializes the calls on one object, moves and destruction included.

- `PipelineCache` move and destruction are externally synchronized and must not overlap any pipeline creation that uses it
  (the header says "host synchronization is the application's; nothing is tracked or locked here").
- A cache created **without** the externally synchronized flag is synchronized by the driver for pipeline creation, per
  Vulkan; Terreate neither relies on that for its own state nor adds a lock. A cache created **with** the flag
  (`externally_synchronized`, above) must not be used by two calls at once; `vkCreate*Pipelines` marks it externally
  synchronized in that case (`vk.xml`).
- `getData()` and `info()` make `vkGetPipelineCacheData` calls (no externally synchronized parameter in `vk.xml`) and write nothing
  in Terreate; `mergePipelineCaches` takes the destination by non-const reference, and `vk.xml` marks `dstCache` "maybe" externally synchronized; treat the destination as externally synchronized. The sources are only read.
- The pure description and header functions (`validatePipelineCacheDescription`, the header observation) touch only their
  arguments.
