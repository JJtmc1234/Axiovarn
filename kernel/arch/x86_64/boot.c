/* SPDX-License-Identifier: GPL-3.0-only */
/* Boot entry for Axiovarn on x86-64 via the Limine boot protocol.
 * Owner: L06-W02. Request IDs and structs come from <ax/limine.h>
 * (vendored upstream header, see third_party/limine-protocol/README.md). */
#include <stddef.h>
#include <stdint.h>
#include <ax/limine.h>
#include <ax/boot.h>
#include <ax/boot_requests.h>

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

/* Config modules (limine.conf `module_path:`) arrive in the response; we ask for
 * no internal modules, so internal_module_count stays 0. */
__attribute__((used, section(".limine_requests")))
volatile struct limine_module_request limine_module_request = {
    .id = LIMINE_MODULE_REQUEST_ID,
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

const struct limine_framebuffer *ax_boot_framebuffer(void)
{
    struct limine_framebuffer_response *r = limine_framebuffer_request.response;

    if (r == NULL || r->framebuffer_count == 0 || r->framebuffers == NULL ||
        r->framebuffers[0] == NULL)
        return NULL;
    if (r->framebuffers[0]->memory_model != LIMINE_FRAMEBUFFER_RGB)
        return NULL;
    return r->framebuffers[0];
}

#define MODULE_SCAN_MAX 64
#define PATH_MAX_LEN 256

static size_t bounded_len(const char *s)
{
    size_t n = 0;
    while (n < PATH_MAX_LEN && s[n])
        n++;
    return n;
}

/* 1 if s (NUL-terminated, at most PATH_MAX_LEN) equals t; 0 otherwise. */
static int str_equal(const char *s, const char *t)
{
    size_t a = bounded_len(s), b = bounded_len(t);
    if (a != b || a == PATH_MAX_LEN)
        return 0;
    for (size_t i = 0; i < a; i++)
        if (s[i] != t[i])
            return 0;
    return 1;
}

/* 1 if s ends with suffix, on a '/' boundary or when suffix starts with '/'. */
static int path_ends_with(const char *s, const char *suffix)
{
    size_t a = bounded_len(s), b = bounded_len(suffix);
    if (b == 0 || b > a || a == PATH_MAX_LEN)
        return 0;
    size_t off = a - b;
    if (off != 0 && suffix[0] != '/' && s[off - 1] != '/')
        return 0;
    for (size_t i = 0; i < b; i++)
        if (s[off + i] != suffix[i])
            return 0;
    return 1;
}

const void *ax_boot_module(const char *path, size_t *len)
{
    if (len == NULL)
        return NULL;
    *len = 0;
    if (path == NULL || path[0] == '\0')
        return NULL;

    struct limine_module_response *r = limine_module_request.response;
    if (r == NULL || r->modules == NULL)
        return NULL;

    uint64_t n = r->module_count;
    if (n > MODULE_SCAN_MAX)
        n = MODULE_SCAN_MAX;
    for (uint64_t i = 0; i < n; i++) {
        struct limine_file *f = r->modules[i];
        if (f == NULL || f->address == NULL)
            continue;
        int hit = 0;
        if (f->path != NULL && (str_equal(f->path, path) || path_ends_with(f->path, path)))
            hit = 1;
        else if (f->string != NULL && str_equal(f->string, path))
            hit = 1;
        if (!hit)
            continue;
        *len = (size_t)f->size;
        return f->address;
    }
    return NULL;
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
