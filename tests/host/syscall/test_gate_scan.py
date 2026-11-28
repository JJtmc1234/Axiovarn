#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fixtures for gate_scan.exclusion_gate and for the status table wording. AXV-TEST markers; exit 1 on any failure.
AX_GATE_MUTATE=nodetect makes gate detection report 'not excluded' (mutation: the cases below must then fail by name)."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate_scan
real = gate_scan.exclusion_gate
gate = (lambda p, t: None) if os.environ.get('AX_GATE_MUTATE') == 'nodetect' else real
GATED = """ifneq ($(AX_PROC_ENABLE),1)
KSRC_EXCLUDE += $(wildcard kernel/proc/*.c)
KSRC_EXCLUDE += kernel/syscall/ops_wire.c
else
AX_CONFIG_CFLAGS += -DAX_PROC_ENABLE
endif
"""
UNGATED = "# no exclusion of the wiring file\nKSRC_EXCLUDE += kernel/console/fb_x.c\n"
UNCOND = "KSRC_EXCLUDE += kernel/syscall/ops_wire.c\n"
ELSE_FORM = "ifeq ($(AX_PROC_ENABLE),1)\nAX_CONFIG_CFLAGS += -DAX_PROC_ENABLE\nelse\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"
OTHER_FILE = "ifneq ($(AX_PROC_ENABLE),1)\nKSRC_EXCLUDE += kernel/proc/proc.c\nendif\n"
W = 'kernel/syscall/ops_wire.c'
p = f = 0
def chk(name, ok):
    global p, f
    print(f"AXV-TEST {'PASS' if ok else 'FAIL'} gate_scan.{name}")
    if ok: p += 1
    else: f += 1
chk('unconditional_wiring_not_excluded_is_in_main', gate(W, [UNGATED]) is None)
chk('no_makefiles_at_all_is_in_main', gate(W, []) is None)
chk('gated_by_ifneq_var_1_reports_the_variable', gate(W, [GATED]) == ('AX_PROC_ENABLE=1',))
chk('gated_by_else_branch_of_ifeq_reports_the_variable', gate(W, [ELSE_FORM]) == ('AX_PROC_ENABLE=1',))
chk('gate_is_read_from_any_fragment_not_hardcoded_to_proc', gate(W, [UNGATED, GATED.replace('AX_PROC_ENABLE', 'AX_WIRE_X')]) == ('AX_WIRE_X=1',))
chk('exclusion_outside_any_conditional_is_unconditional', gate(W, [UNCOND]) == ('unconditional',))
chk('other_file_gated_does_not_gate_the_wiring_file', gate(W, [OTHER_FILE]) is None)
chk('endif_closes_the_gate_exclusion_after_it_is_unconditional', gate(W, ["ifneq ($(A),1)\nKSRC_EXCLUDE += x.c\nendif\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\n"]) == ('unconditional',))
print(f"AXV-TEST END gate_scan pass={p} fail={f} skip=0")
sys.exit(1 if f else 0)
