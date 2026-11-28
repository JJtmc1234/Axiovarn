#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation check for the ACPI power MOCK harness: shows the tests CAN fail. Each mutation changes one thing
# in a scratch copy of apm_tables.h / apm_ports.h; the suite must then FAIL. A mutation that still passes
# ("SURVIVED") means the tests do not cover that behavior. Baseline (no mutation) must pass first.
# Scratch: mktemp -d under ${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}}; only that dir is removed.
# Exit: 0 every mutation killed, 1 something survived or did not apply, 77 no python3, 2 setup error.
cd "$(dirname "$0")/../../.." || exit 2
command -v python3 >/dev/null 2>&1 || { echo "SKIP: no python3"; exit 77; }
SRC=tests/host/acpi_power
base=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/acpi_power_mut.XXXXXX") || exit 2
case "$T" in "$base"/acpi_power_mut.*) ;; *) echo "bad scratch dir"; exit 2;; esac
trap 'rm -rf "$T"' EXIT INT TERM HUP
export TMPDIR="$T"   # keep compiler temporaries out of /tmp

echo "=== MOCK mutation check of the ACPI power harness ==="
mkdir "$T/base" && cp "$SRC"/apm_*.h "$SRC"/test_builders.c "$SRC"/test_ports.c "$T/base/" || exit 2
if ! AXP_DIR="$T/base" "$SRC/run.sh" >"$T/base.out" 2>&1; then
	echo "baseline FAILS, fix the tests first:"; tail -20 "$T/base.out"; exit 1
fi
echo "baseline passes"

# file~name~exact text to replace~replacement (each must occur exactly once)
cat >"$T/muts.txt" <<'MUTS'
apm_tables.h~checksum sign~(uint8_t)(0u - s)~(uint8_t)(0u + s)
apm_tables.h~PM1a_CNT offset~#define APM_FADT_PM1A_CNT      64~#define APM_FADT_PM1A_CNT      60
apm_tables.h~SMI_CMD offset~#define APM_FADT_SMI_CMD       48~#define APM_FADT_SMI_CMD       52
apm_tables.h~FLAGS offset~#define APM_FADT_FLAGS        112~#define APM_FADT_FLAGS        108
apm_tables.h~X_PM1a_CNT offset~#define APM_FADT_X_PM1A_CNT   172~#define APM_FADT_X_PM1A_CNT   176
apm_tables.h~byte prefix~p[0] = 0x0A; p[1] = (uint8_t)v;~p[0] = 0x0B; p[1] = (uint8_t)v;
apm_tables.h~word byte order~apm_put16(p + 1, (uint16_t)v);~apm_put16(p + 1, (uint16_t)(v << 8));
apm_tables.h~dword prefix~p[0] = 0x0C; apm_put32(p + 1, v);~p[0] = 0x0B; apm_put32(p + 1, v);
apm_tables.h~PkgLength off by one~size_t total = content + 1;~size_t total = content;
apm_tables.h~NumElements~c->form == APM_S5_BIG_NUMEL ? 0xFF : 0x04~c->form == APM_S5_BIG_NUMEL ? 0xFF : 0x03
apm_tables.h~truncate-last cut~case APM_S5_TRUNC_LAST:   cut = n - 1;      break;~case APM_S5_TRUNC_LAST:   cut = n - 2;      break;
apm_tables.h~FADT cap check~c->len < APM_SDT_HDR_LEN || c->len > cap~c->len < APM_SDT_HDR_LEN
apm_tables.h~DSDT cap check~if (APM_SDT_HDR_LEN + n > cap)~if (APM_SDT_HDR_LEN + n > cap + 1)
apm_tables.h~root prefix~body[n++] = 0x5C;~body[n++] = 0x5B;
apm_tables.h~string decoy~body[n++] = 0x0D; memcpy(body + n, "_S5_", 4);~body[n++] = 0x08; memcpy(body + n, "_S5_", 4);
apm_tables.h~reserved elements~el[el_len++] = 0x00;\n	el[el_len++] = 0x00;~el[el_len++] = 0x00;\n	el[el_len++] = 0x01;
apm_tables.h~bad checksum knob~t[APM_CSUM_OFF] ^= 0xFF;~t[APM_CSUM_OFF] ^= 0x00;
apm_tables.h~q35 reset value~c.reset_value = 0x0f;~c.reset_value = 0x06;
apm_tables.h~q35 flags~c.flags = 0x84a5;~c.flags = 0x84a1;
apm_tables.h~q35 enable/disable~c.acpi_enable = 0x02;~c.acpi_enable = 0xf1;
apm_tables.h~pc PM1a control~c.pm1a_cnt = 0xb004;~c.pm1a_cnt = 0xb008;
apm_tables.h~pc keeps reset bit~c.flags = 0x80a5;~c.flags = 0x84a5;
apm_tables.h~observed S5 values~struct apm_dsdt_cfg c = { APM_S5_OK, APM_ENC_ZEROONE, 0, 0, 0 };~struct apm_dsdt_cfg c = { APM_S5_OK, APM_ENC_ZEROONE, 0, 1, 0 };
apm_ports.h~write width mask~val &= apm_mask(width);\n	apm_ports_log(port, width, 1, val);~apm_ports_log(port, width, 1, val);
apm_ports.h~drop counter~apm_ports.dropped++;~(void)0;
apm_ports.h~default value~.dflt = 0xFFFFFFFFu~.dflt = 0
apm_ports.h~sequence end repeats last~if (s->pos + 1 < s->n)~if (s->pos + 1 < s->n - 1)
apm_ports.h~hook not called~apm_ports.hook(port, width, val, apm_ports.hook_ctx);~(void)apm_ports.hook;
apm_ports.h~log order index~return (int)i;\n	return -1;\n}\n\nstatic inline void apm_ports_dump~return (int)i + 1;\n	return -1;\n}\n\nstatic inline void apm_ports_dump
MUTS

killed=0; survived=0; bad=0; i=0
while IFS='~' read -r f name from to; do
	i=$((i+1))
	d="$T/m$i"; mkdir "$d" && cp "$T/base"/* "$d/" || exit 2
	if ! python3 -I - "$d/$f" "$from" "$to" <<'PY'
import sys
p, a, b = sys.argv[1], sys.argv[2].replace('\\n', '\n'), sys.argv[3].replace('\\n', '\n')
s = open(p).read()
if s.count(a) != 1:
    sys.exit(3)
open(p, 'w').write(s.replace(a, b))
PY
	then echo "NOAPPLY   $name (pattern not found exactly once; update mutate.sh)"; bad=$((bad+1)); continue; fi
	if AXP_DIR="$d" "$SRC/run.sh" >"$d/out" 2>&1; then
		echo "SURVIVED  $name"; survived=$((survived+1))
	else
		echo "killed    $name"; killed=$((killed+1))
	fi
done <"$T/muts.txt"
echo "mutations: $killed killed, $survived survived, $bad did not apply"
[ "$survived" -eq 0 ] && [ "$bad" -eq 0 ]
