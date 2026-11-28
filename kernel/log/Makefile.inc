# SPDX-License-Identifier: GPL-3.0-only
# kernel/log/Makefile.inc - kernel log unit (T011). dmesg read API: L14-W03.
# Append-only (+=), never sets the default goal. The kernel build globs kernel/**/*.c, so
# this only lists the unit. Host tests: tests/klog/run.sh run_smoke.sh run_glue.sh,
# tests/host/dmesg/run.sh, tests/host/dmesg-tool/run.sh. Owners: klog_core W02, klog/klog_fmt W01, dmesg W03.
LOG_SRCS += kernel/log/klog_core.c kernel/log/klog.c kernel/log/klog_fmt.c kernel/log/dmesg.c
