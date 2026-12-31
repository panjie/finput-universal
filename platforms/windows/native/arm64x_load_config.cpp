// A hybrid image needs a load configuration in both views. The native ARM64
// view carries the ARM64X dynamic relocation table; the x64/EC view also points
// CHPEMetadataPointer at __chpe_metadata so Windows and ARM64EC hosts see the
// hybrid code map and OS dispatch slots.
#include <cstddef>
#include <windows.h>

static_assert(offsetof(IMAGE_LOAD_CONFIG_DIRECTORY64, CHPEMetadataPointer) == 0xC8);
static_assert(offsetof(IMAGE_LOAD_CONFIG_DIRECTORY64, DynamicValueRelocTableOffset) == 0xE0);
static_assert(offsetof(IMAGE_LOAD_CONFIG_DIRECTORY64, DynamicValueRelocTableSection) == 0xE4);

#if defined(__x86_64__) || defined(_M_X64) || defined(_M_ARM64EC)
extern "C" const ULONG __chpe_metadata[];
#endif

extern "C" const IMAGE_LOAD_CONFIG_DIRECTORY64 _load_config_used
#if defined(__GNUC__)
    __attribute__((aligned(8)))
#endif
    = {
        sizeof(IMAGE_LOAD_CONFIG_DIRECTORY64), // Size
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0,             // through GuardFlags
        {0, 0, 0, 0},                           // CodeIntegrity
        0, 0, 0, 0, 0,                          // through DynamicValueRelocTable
#if defined(__x86_64__) || defined(_M_X64) || defined(_M_ARM64EC)
        (ULONGLONG)(ULONG_PTR)__chpe_metadata,  // CHPEMetadataPointer
#else
        0,
#endif
    };
