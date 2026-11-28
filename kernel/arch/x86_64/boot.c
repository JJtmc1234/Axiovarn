/* Boot entry for Axiovarn on x86-64 via the Limine boot protocol.
 * Owner: L06-W02. Request IDs and structs come from <ax/limine.h>
 * (vendored upstream header, see third_party/limine-protocol/README.md). */
#include <stddef.h>
#include <stdint.h>
#include <ax/limine.h>
#include <ax/boot.h>

extern void kmain(void);

#define BOOT_STACK_SIZE 65536

__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t limine_requests_start[4] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
volatile uint64_t limine_base_revision[3] = LIMINE_BASE_REVISION(4);

__attribute__((used, section(".limine_requests")))
volatile struct limine_firmware_type_request limine_firmware_type_request = {
    .id = LIMINE_FIRMWARE_TYPE_REQUEST_ID,
    .revision = 0,
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_hhdm_request limine_hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0,
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_memmap_request limine_memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0,
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_framebuffer_request limine_framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0,
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_rsdp_request limine_rsdp_request = {
    .id = LIMINE_RSDP_REQUEST_ID,
    .revision = 0,
};

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t limine_requests_end[2] = LIMINE_REQUESTS_END_MARKER;

static struct {
    uint8_t stack[BOOT_STACK_SIZE];
    uint8_t top[16]; /* stack grows down from &boot_stack.top */
} boot_stack __attribute__((aligned(16)));

static struct ax_boot_info boot_info;

/* Copied out of Limine's (bootloader-reclaimable) memory so users never
 * depend on it. 256 entries is plenty for QEMU; extra ones are dropped. */
#define AX_MEMMAP_MAX 256
static struct ax_memmap_entry memmap[AX_MEMMAP_MAX];
static size_t memmap_count;
static size_t memmap_dropped;

size_t ax_boot_memmap_count(void)
{
    return memmap_count;
}

size_t ax_boot_memmap_dropped(void)
{
    return memmap_dropped;
}

const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i)
{
    return i < memmap_count ? &memmap[i] : NULL;
}

static uint32_t map_type(uint64_t t)
{
    switch (t) {
    case LIMINE_MEMMAP_USABLE:                 return AX_MEM_USABLE;
    case LIMINE_MEMMAP_RESERVED:               return AX_MEM_RESERVED;
    case LIMINE_MEMMAP_ACPI_RECLAIMABLE:       return AX_MEM_ACPI_RECLAIMABLE;
    case LIMINE_MEMMAP_ACPI_NVS:               return AX_MEM_ACPI_NVS;
    case LIMINE_MEMMAP_BAD_MEMORY:             return AX_MEM_BAD;
    case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE: return AX_MEM_BOOTLOADER_RECLAIMABLE;
    case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES: return AX_MEM_KERNEL_AND_MODULES;
    case LIMINE_MEMMAP_FRAMEBUFFER:            return AX_MEM_FRAMEBUFFER;
    case LIMINE_MEMMAP_RESERVED_MAPPED:        return AX_MEM_RESERVED_MAPPED;
    default:                                   return AX_MEM_UNKNOWN;
    }
}

const struct ax_boot_info *ax_boot_info(void)
{
    return &boot_info;
}

static void halt_forever(void)
{
    for (;;)
        __asm__ volatile("cli; hlt");
}

/* Called on our own stack. Halts silently if the bootloader does not
 * support our base revision (no serial driver is up yet). */
__attribute__((noreturn, used))
static void boot_main(void)
{
    if (!LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision))
        halt_forever();

    if (limine_hhdm_request.response)
        boot_info.hhdm_offset = limine_hhdm_request.response->offset;

    if (limine_rsdp_request.response && limine_rsdp_request.response->address) {
        uint64_t a = (uint64_t)(uintptr_t)limine_rsdp_request.response->address;
        /* Normalize to physical. Checked in PROTOCOL.md (upstream commit 877c2d4):
         * line 261 says the RSDP address is physical for base revision 3 only;
         * line 282 says revision 4 returns it virtual (HHDM) again. I did not
         * read the rule for revisions 0-2 or 5+ for this; the check below
         * covers any HHDM address regardless. UEFI boot with revision 4 logged
         * "Found RSDP at 0xfe6b000" in Limine's own output (not compared to
         * rsdp_phys at runtime). */
        if (boot_info.hhdm_offset && a >= boot_info.hhdm_offset)
            a -= boot_info.hhdm_offset;
        boot_info.rsdp_phys = a;
    }

    if (limine_memmap_request.response) {
        struct limine_memmap_response *r = limine_memmap_request.response;
        for (uint64_t i = 0; i < r->entry_count; i++) {
            if (memmap_count >= AX_MEMMAP_MAX) {
                memmap_dropped++;
                continue;
            }
            memmap[memmap_count].base = r->entries[i]->base;
            memmap[memmap_count].length = r->entries[i]->length;
            memmap[memmap_count].type = map_type(r->entries[i]->type);
            memmap_count++;
        }
    }

    kmain();
    halt_forever();
    __builtin_unreachable();
}

/* Naked: no prologue, so the stack switch happens before any C frame. */
__attribute__((naked, noreturn, used, section(".text")))
void _start(void)
{
    __asm__ volatile(
        "cli\n\t"
        "cld\n\t"
        "lea %0, %%rsp\n\t"
        "xor %%ebp, %%ebp\n\t"
        "call %P1\n\t"
        "ud2\n\t"
        :
        : "m"(boot_stack.top), "i"(boot_main));
}
