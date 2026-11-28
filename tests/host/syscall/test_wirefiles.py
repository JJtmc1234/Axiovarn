#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fixtures for wirefiles.py (second wiring file support). AXV-TEST markers; exit 1 on failure.
AX_WIRE_MUTATE=firstonly|nopfx|nogate must make the cases that need that rule fail BY NAME."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wirefiles as wf, gate_scan
p = f = 0
def chk(n, ok, got=None):
    global p, f
    print(f"AXV-TEST {'PASS' if ok else 'FAIL'} wirefiles.{n}" + ('' if ok or got is None else f' (got {got})'))
    if ok: p += 1
    else: f += 1
def W(file, ops, mk=''):
    return {'file': file, 'ops': set(ops), 'mk': mk}
def state(path, mk):
    r = gate_scan.scan(path, [('k/Makefile.inc', mk)]); return wf.wire_state(r)
NET_GATED = "ifneq ($(AX_NET_ENABLE),1)\nKSRC_EXCLUDE += kernel/syscall/ops_net_wire.c\nendif\n"
PROC_GATED = "ifneq ($(AX_PROC_ENABLE),1)\nKSRC_EXCLUDE += kernel/syscall/ops_wire.c\nendif\n"
def wires(proc_mk, net_mk):
    out = []
    for name, ops, mk in (('ops_wire.c', {'getpid', 'fork'}, proc_mk), ('ops_net_wire.c', {'sock'}, net_mk)):
        st, g = state('kernel/syscall/' + name, mk)
        out.append({'file': name, 'ops': ops, 'state': st, 'gates': g})
    return out
chk('discover_finds_both_wiring_files_only', wf.discover(['ops_wire.c', 'ops_net_wire.c', 'ops_test_shutdown.c', 'handlers.c', 'ops_wire.h', 'ops_x_wire.c.orig']) == ['ops_net_wire.c', 'ops_wire.c'])
chk('proc_wiring_parsed_only_ax_proc_sys_and_needs_proc_h', wf.wired_ops('ops_wire.c', '.getpid = ax_proc_sys_getpid, .x = ax_other,', True) == {'getpid'} and wf.wired_ops('ops_wire.c', '.getpid = ax_proc_sys_getpid,', False) == set())
chk('generic_wiring_parses_designated_assignments', wf.wired_ops('ops_net_wire.c', '.sock = &ax_net_sock_ops, /* .old = ax_gone, */ // .y = ax_gone2\n .z = NULL,') == {'sock'})
w = wires(PROC_GATED, NET_GATED)
chk('net_wiring_gated_prints_its_own_variable', (wf.cell('sock', 'L10', w) or '').startswith('sock: gated (AX_NET_ENABLE=1), not in the default image'), wf.cell('sock', 'L10', w))
chk('proc_wiring_gated_prints_its_own_variable', (wf.cell('getpid', 'W11', w) or '').startswith('getpid: gated (AX_PROC_ENABLE=1)'), wf.cell('getpid', 'W11', w))
chk('dotted_op_matches_its_base_slot_wiring', (wf.cell('sock.socketpair', 'L10', w) or '').startswith('sock.socketpair: gated (AX_NET_ENABLE=1)'), wf.cell('sock.socketpair', 'L10', w))
w2 = wires(PROC_GATED, '')
chk('second_wire_ungated_is_in_main_while_first_stays_gated', wf.cell('sock', 'L10', w2) == 'sock: in main (L10)' and 'gated' in (wf.cell('getpid', 'W11', w2) or ''), (wf.cell('sock', 'L10', w2), wf.cell('getpid', 'W11', w2)))
w3 = wires('', NET_GATED)
chk('first_ungated_second_gated_is_still_gated', wf.cell('getpid', 'W11', w3) == 'getpid: in main (W11)' and 'gated (AX_NET_ENABLE=1)' in (wf.cell('sock', 'L10', w3) or ''), wf.cell('sock', 'L10', w3))
chk('unwired_op_has_no_cell', wf.cell('brk', 'L04', w) is None)
two = [{'file': 'a', 'ops': {'x'}, 'state': 'in main', 'gates': ()}, {'file': 'b', 'ops': {'x'}, 'state': 'gated', 'gates': ('V=1',)}]
chk('same_op_in_two_files_strongest_claim_wins_gated_over_in_main', (wf.cell('x', 'o', two) or '').startswith('x: gated (V=1)') and (wf.cell('x', 'o', two[::-1]) or '').startswith('x: gated (V=1)'))
try:
    wf.wire_state(gate_scan.scan('kernel/syscall/ops_net_wire.c', [('k/Makefile.inc', 'KSRC_EXCLUDE += $(if $(X),,kernel/syscall/ops_net_wire.c)\n')])); ok = False
except ValueError as e: ok = 'cannot determine gating' in str(e)
chk('unreadable_gate_on_second_wiring_file_is_an_error_not_in_main', ok)
chk('two_wire_files_gated_by_different_flags_are_independent_in_gate_scan', state('kernel/syscall/ops_net_wire.c', PROC_GATED + NET_GATED) == ('gated', ('AX_NET_ENABLE=1',)))
chk('other_wires_exclusion_does_not_gate_this_wire', state('kernel/syscall/ops_net_wire.c', PROC_GATED) == ('in main', ()))
print(f'AXV-TEST END wirefiles pass={p} fail={f} skip=0')
sys.exit(1 if f else 0)
