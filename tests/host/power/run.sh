#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for kernel/power/power.c, plus mutants that the test must catch.
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
set -e
cd "$(dirname "$0")/../../.."
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
T=$(mktemp -d "$base/power.XXXXXX"); trap 'rm -rf "$T"' EXIT INT TERM
CFLAGS="-g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -DAX_POWER_MOCK_HW -Ikernel/include -Ikernel/power"
build() { ${CC:-clang} $CFLAGS "$1" tests/host/power/test_power.c -o "$2"; }
ulimit -c 0
build kernel/power/power.c "$T/t"
"$T/t"
echo "=== power_init.c field mapping ==="
if [ -f kernel/acpi/acpi_fadt.h ]; then
    ${CC:-clang} -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
      -Ikernel/include -Ikernel/power tests/host/power/test_power_init.c kernel/power/power_init.c -o "$T/ti"
    "$T/ti"
    for m in 's/h->s5_known = (f->s5_status == AX_AML_OK);/h->s5_known = (f->slp_typa != 0);/' \
             's/h->pm1b_cnt = f->pm1b_cnt_blk;/h->pm1b_cnt = f->pm1a_cnt_blk;/' \
             's/h->reset_value = f->reset_value;/h->reset_value = 0;/'; do
        cp kernel/power/power_init.c "$T/mi.c"; sed -i "$m" "$T/mi.c"
        if cmp -s kernel/power/power_init.c "$T/mi.c"; then echo "MUTANT power_init: sed changed nothing"; exit 1; fi
        ${CC:-clang} -Wall -Wextra -Ikernel/include -Ikernel/power tests/host/power/test_power_init.c "$T/mi.c" -o "$T/mit"
        if "$T/mit" >/dev/null 2>&1; then echo "MUTANT power_init: SURVIVED ($m)"; exit 1; else echo "MUTANT power_init: killed"; fi
    done
else
    echo "SKIPPED: kernel/acpi/acpi_fadt.h is not in this tree, the field-mapping test did NOT run (not a pass)"
fi
echo "=== power_selftest.c (QEMU runner contract, MOCK) ==="
stbuild() { # mode expect_reboot src out
    ${CC:-clang} -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
      -DAX_POWER_MOCK_HW -DAX_BOOT_TEST -DAX_POWER_SELFTEST_MODE="$1" -DEXPECT_REBOOT="$2" \
      -Ikernel/include -Ikernel/power "$3" tests/host/power/test_power_selftest.c -o "$4"
}
for m in "shutdown 0" "reboot 1" "reboot_counter 1"; do
    set -- $m
    stbuild "$1" "$2" kernel/power/power_selftest.c "$T/st"
    "$T/st"
done
sn=0; sbad=0
stmutant() { # name sed-expr mode expect
    sn=$((sn+1)); cp kernel/power/power_selftest.c "$T/sm.c"; sed -i "$2" "$T/sm.c"
    if cmp -s kernel/power/power_selftest.c "$T/sm.c"; then echo "MUTANT selftest $1: sed changed nothing"; sbad=$((sbad+1)); return; fi
    cp kernel/power/power_hw.h "$T/power_hw.h"
    if stbuild "$3" "$4" "$T/sm.c" "$T/smt" -I"$T" 2>/dev/null && ! "$T/smt" >/dev/null 2>&1; then echo "MUTANT selftest $1: killed"
    else echo "MUTANT selftest $1: SURVIVED or broken"; sbad=$((sbad+1)); fi
}
stmutant counter_not_stored 's/cmos_write(CMOS_BOOT_COUNTER, n);/cmos_write(CMOS_BOOT_COUNTER, (u8)(n - 1));/' reboot 1
stmutant wrong_index     's/#define CMOS_BOOT_COUNTER 0x40/#define CMOS_BOOT_COUNTER 0x41/' shutdown 0
stmutant second_boot_gt2 's/if (n > 1) {/if (n > 2) {/' reboot 1
stmutant no_reboot_call  's/^\tax_power_reboot();/\tax_power_off();/' reboot 1
stmutant no_shutdown_msg 's/power: shutdown requested/power: shutdown done/' shutdown 0
echo "selftest mutants: $sn run, $sbad problem(s)"
[ "$sbad" -eq 0 ]
echo "=== mutants (each must make the test FAIL) ==="
n=0; bad=0
mutant() { # name sed-expression
    n=$((n+1)); cp kernel/power/power.c "$T/m.c"; sed -i "$2" "$T/m.c"
    if cmp -s kernel/power/power.c "$T/m.c"; then echo "MUTANT $1: sed changed nothing (broken mutant)"; bad=$((bad+1)); return; fi
    cp kernel/power/power_hw.h "$T/power_hw.h"
    if ${CC:-clang} $CFLAGS -I"$T" "$T/m.c" tests/host/power/test_power.c -o "$T/mt" 2>"$T/err"; then
        if "$T/mt" >/dev/null 2>&1; then echo "MUTANT $1: SURVIVED (test too weak)"; bad=$((bad+1)); else echo "MUTANT $1: killed"; fi
    else echo "MUTANT $1: does not compile"; bad=$((bad+1)); fi
}
mutant slp_typ_shift      's/(((t) \& 7u) << 10)/(((t) \& 7u) << 8)/'
mutant slp_en_bit         's/(1u << 13))/(1u << 12))/'
mutant no_rmw             's/u16 v = pw_inw((u16)port);/u16 v = 0;/'
mutant skip_pm1b          's/if (g_hw.pm1b_cnt)/if (0)/'
mutant en_before_typ      's/pm1_write(g_hw.pm1a_cnt, g_hw.slp_typ_a, false);/pm1_write(g_hw.pm1a_cnt, g_hw.slp_typ_a, true);/'
mutant no_cli             's/^\tpw_cli();$/\t;/'
mutant sci_poll_limit      's/SCI_EN_POLLS   3000u/SCI_EN_POLLS   30u/'
mutant port_range_pm1a     's/g_hw.pm1a_cnt > 0xFFFFu) g_hw.pm1a_cnt = 0;/0) g_hw.pm1a_cnt = 0;/'
mutant acpi_enable_value  's/pw_outb((u16)g_hw.smi_cmd, g_hw.acpi_enable)/pw_outb((u16)g_hw.smi_cmd, g_hw.acpi_disable)/'
mutant cf9_second_value   's/(v | 0x0Eu)/(v | 0x06u)/'
mutant cf9_no_preserve    's/pw_inb(0xCF9) \& ~0x04u/0/'
mutant kbc_command        's/pw_outb(0x64, 0xFE)/pw_outb(0x64, 0xFF)/'
mutant reset_no_check_sup 's/!g_hw_set || !g_hw.reset_sup/!g_hw_set/'
mutant reset_addr_trunc   's/if (g_hw.reset_addr > 0xFFFFu)/if (0)/'
mutant no_triple          's/pw_triple_fault();/pw_halt();/'
mutant order_kbc_first    's/^\treset_via_cf9();$/\tTMP();/;s/^\treset_via_kbc();$/\treset_via_cf9();/;s/^\tTMP();$/\treset_via_kbc();/'
mutant halt_message       's/still running; halting/done/'
echo "mutants: $n run, $bad problem(s)"
[ "$bad" -eq 0 ]
