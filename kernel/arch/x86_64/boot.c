/* Boot entry for Axiovarn on x86-64 via the Limine boot protocol.
 * Owner: L06-W02. Request IDs and structs come from <ax/limine.h>
 * (vendored upstream header, see third_party/limine-protocol/README.md). */
#include <stdint.h>
#include <ax/limine.h>

extern void kmain(void);

#define BOOT_STACK_SIZE 65536

__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t limine_requests_start[4] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
volatile uint64_t limine_base_revision[3] = LIMINE_BASE_REVISION(3);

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

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t limine_requests_end[2] = LIMINE_REQUESTS_END_MARKER;

static struct {
    uint8_t stack[BOOT_STACK_SIZE];
    uint8_t top[16]; /* stack grows down from &boot_stack.top */
} boot_stack __attribute__((aligned(16)));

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
