#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fixtures for gate_scan.scan (the Makefile.inc KSRC_EXCLUDE reader behind the status table wording). AXV-TEST markers; exit 1 on any failure.
AX_GATE_MUTATE=<rule> switches one reader rule off (nodetect, nocont, novars, basename, noquote, lastwins, nounknown, noassign): the cases
that need that rule must then fail BY NAME. Cases (a)-(g) are W15's mutants."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate_scan
W = 'kernel/syscall/ops_wire.c'
def scan(frags):
    if os.environ.get('AX_GATE_MUTATE') == 'nodetect': return {'kind': 'none', 'gates': (), 'hits': [], 'unknown': []}
    return gate_scan.scan(W, [(f'f{i}/Makefile.inc', t) for i, t in enumerate(frags)])
GATED = "ifneq ($(AX_PROC_ENABLE),1)\nKSRC_EXCLUDE += $(wildcard kernel/proc/*.c)\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nelse\nAX_CONFIG_CFLAGS += -DAX_PROC_ENABLE\nendif\n"
UNGATED = "# no exclusion of the wiring file\nKSRC_EXCLUDE += kernel/console/fb_x.c\n"
UNCOND = "KSRC_EXCLUDE += kernel/syscall/ops_wire.c\n"
ELSE_FORM = "ifeq ($(AX_PROC_ENABLE),1)\nAX_CONFIG_CFLAGS += -DAX_PROC_ENABLE\nelse\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"
OTHER_FILE = "ifneq ($(AX_PROC_ENABLE),1)\nKSRC_EXCLUDE += kernel/proc/proc.c\nendif\n"
p = f = 0
def chk(name, ok, got=None):
    global p, f
    print(f"AXV-TEST {'PASS' if ok else 'FAIL'} gate_scan.{name}" + ('' if ok or got is None else f" (got {got})"))
    if ok: p += 1
    else: f += 1
def kind(frags): r = scan(frags); return r['kind'], r['gates']
# the 8 original cases
chk('unconditional_wiring_not_excluded_is_in_main', kind([UNGATED])[0] == 'none')
chk('no_makefiles_at_all_is_in_main', kind([])[0] == 'none')
chk('gated_by_ifneq_var_1_reports_the_variable', kind([GATED]) == ('gated', ('AX_PROC_ENABLE=1',)), kind([GATED]))
chk('gated_by_else_branch_of_ifeq_reports_the_variable', kind([ELSE_FORM]) == ('gated', ('AX_PROC_ENABLE=1',)), kind([ELSE_FORM]))
chk('gate_is_read_from_any_fragment_not_hardcoded_to_proc', kind([UNGATED, GATED.replace('AX_PROC_ENABLE', 'AX_WIRE_X')]) == ('gated', ('AX_WIRE_X=1',)))
chk('exclusion_outside_any_conditional_is_unconditional', kind([UNCOND])[0] == 'unconditional')
chk('other_file_gated_does_not_gate_the_wiring_file', kind([OTHER_FILE])[0] == 'none')
chk('endif_closes_the_gate_exclusion_after_it_is_unconditional', kind(["ifneq ($(A),1)\nKSRC_EXCLUDE += x.c\nendif\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\n"])[0] == 'unconditional')
# W15's mutants (a)-(g)
chk('a_assign_forms_colon_equals_equals_and_question_equals_are_exclusions', all(kind([f"KSRC_EXCLUDE {op} kernel/syscall/ops_wire.c\n"])[0] == 'unconditional' for op in (':=', '=', '?=', '+=')))
chk('b_if_function_around_the_file_is_cannot_tell_not_none', kind(["KSRC_EXCLUDE += $(if $(AX_PROC_ENABLE),,kernel/syscall/ops_wire.c)\n"])[0] == 'unknown')
chk('c_continuation_line_is_joined', kind(["KSRC_EXCLUDE += kernel/x.c \\\n    kernel/syscall/ops_wire.c\n"])[0] == 'unconditional')
chk('c_continuation_line_inside_a_gate_is_gated', kind(["ifneq ($(V),1)\nKSRC_EXCLUDE += kernel/x.c \\\n  kernel/syscall/ops_wire.c\nendif\n"]) == ('gated', ('V=1',)))
chk('d_variable_indirection_is_expanded', kind(["X = kernel/syscall/ops_wire.c\nKSRC_EXCLUDE += $(X)\n"])[0] == 'unconditional')
chk('d_variable_indirection_defined_in_another_fragment_and_gated', kind(["X := kernel/syscall/ops_wire.c\n", "ifneq ($(V),1)\nKSRC_EXCLUDE += ${X}\nendif\n"]) == ('gated', ('V=1',)))
chk('e_same_basename_in_another_directory_is_not_this_file', kind(["KSRC_EXCLUDE += kernel/other/ops_wire.c\n"])[0] == 'none')
chk('e_gated_other_directory_does_not_gate_this_file', kind(["ifneq ($(V),1)\nKSRC_EXCLUDE += kernel/other/ops_wire.c\nendif\n"])[0] == 'none')
chk('e_bare_basename_is_cannot_tell_directory_unknown', kind(["KSRC_EXCLUDE += ops_wire.c\n"])[0] == 'unknown')
chk('f_quoted_ifneq_form_is_gated', kind(['ifneq "$(V)" "1"\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n']) == ('gated', ('V=1',)))
chk('f_single_quoted_ifneq_form_is_gated', kind(["ifneq '$(V)' '1'\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"]) == ('gated', ('V=1',)))
chk('f_reversed_ifneq_operands_are_gated', kind(["ifneq (1,$(V))\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"]) == ('gated', ('V=1',)))
chk('f_reversed_ifeq_with_else_is_gated', kind(["ifeq (1,$(V))\nX=1\nelse\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"]) == ('gated', ('V=1',)))
chk('f_ifndef_is_active_in_the_default_build_and_ifdef_is_not', kind(["ifndef V\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"])[0] == 'gated' and kind(["ifdef V\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"])[0] == 'none')
chk('f_unparsable_condition_around_the_file_is_cannot_tell', kind(["ifeq $(V) 1\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"])[0] == 'unknown')
chk('f_condition_on_a_variable_a_fragment_assigns_is_cannot_tell', kind(["V ?= 1\nifneq ($(V),1)\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"])[0] == 'unknown')
chk('g_two_fragments_unconditional_beats_gated_whichever_is_last', kind([UNCOND, GATED])[0] == 'unconditional' and kind([GATED, UNCOND])[0] == 'unconditional')
chk('g_all_hits_are_reported', len(scan([GATED, UNCOND])['hits']) == 2)
chk('wildcard_matching_the_file_counts_as_an_exclusion', kind(["KSRC_EXCLUDE += $(wildcard kernel/syscall/*.c)\n"])[0] == 'unconditional')
chk('wildcard_of_another_directory_does_not', kind(["KSRC_EXCLUDE += $(wildcard kernel/proc/*.c)\n"])[0] == 'none')
chk('shell_find_over_the_files_directory_is_cannot_tell', kind(["KSRC_EXCLUDE += $(shell find kernel/syscall -name '*.c')\n"])[0] == 'unknown')
chk('shell_find_over_an_unrelated_directory_is_fine', kind(["KSRC_EXCLUDE += $(shell find $(or $(KERNEL_DIR),kernel)/fs -name '*.c' 2>/dev/null)\n"])[0] == 'none')
print(f"AXV-TEST END gate_scan pass={p} fail={f} skip=0")
sys.exit(1 if f else 0)
